#include "music.h"

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusReply>
#include <QDBusVariant>
#include <QDBusArgument>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>
#include <QVariantMap>

#include <chrono>

#include <unistd.h>

namespace music {

namespace {

// Hyprland's windows, as "class" and "title" pairs; empty off Hyprland.
QList<QPair<QString, QString>> windows() {
    const QByteArray signature = qgetenv("HYPRLAND_INSTANCE_SIGNATURE");
    if (signature.isEmpty())
        return {};
    QString runtime = qEnvironmentVariable("XDG_RUNTIME_DIR");
    if (runtime.isEmpty())
        runtime = QStringLiteral("/run/user/%1").arg(::getuid());
    QLocalSocket socket;
    socket.connectToServer(runtime + QStringLiteral("/hypr/") + QString::fromLocal8Bit(signature) + QStringLiteral("/.socket.sock"));
    if (!socket.waitForConnected(200))
        return {};
    socket.write("j/clients");
    socket.flush();
    QByteArray data;
    // Hyprland writes the answer and closes.
    while (socket.waitForReadyRead(200))
        data += socket.readAll();
    data += socket.readAll();
    QList<QPair<QString, QString>> list;
    for (const QJsonValue &v : QJsonDocument::fromJson(data).array())
        list << qMakePair(v[QStringLiteral("class")].toString(), v[QStringLiteral("title")].toString());
    return list;
}

const QString kPrefix = QStringLiteral("org.mpris.MediaPlayer2.");
const QString kPath = QStringLiteral("/org/mpris/MediaPlayer2");
const QString kPlayer = QStringLiteral("org.mpris.MediaPlayer2.Player");
const QString kProperties = QStringLiteral("org.freedesktop.DBus.Properties");

}  // namespace

bool isMusicApp(const QString &service) {
    // The app's part of the name, e.g. "firefox.instance_1_23".
    const QString app = service.mid(kPrefix.size()).section('.', 0, 0).toLower();
    static const QStringList notMusic{
        QStringLiteral("firefox"), QStringLiteral("chromium"), QStringLiteral("chrome"), QStringLiteral("brave"),
        QStringLiteral("vivaldi"), QStringLiteral("zen"), QStringLiteral("edge"), QStringLiteral("opera"),
        QStringLiteral("librewolf"), QStringLiteral("plasma-browser-integration"), QStringLiteral("vesktop"),
        QStringLiteral("discord"), QStringLiteral("webcord"), QStringLiteral("teams"), QStringLiteral("zoom"),
        QStringLiteral("slack"), QStringLiteral("kdeconnect"), QStringLiteral("playerctld"),
    };
    return service.startsWith(kPrefix) && !app.isEmpty() && !notMusic.contains(app);
}

bool isSpotifyWindow(const QString &windowClass, const QString &windowTitle, const QString &title) {
    return windowClass.contains(QLatin1String("open.spotify.com")) && !title.isEmpty()
           && (windowTitle == title || windowTitle.startsWith(title + QStringLiteral(" • ")));
}

const Player *pick(const QList<Player> &players) {
    const Player *best = nullptr;
    for (const Player &p : players) {
        if (p.status != QLatin1String("Playing") || !(isMusicApp(p.service) || p.spotifyWeb) || p.title.isEmpty())
            continue;
        if (isSpotify(p))
            return &p;
        if (!best)
            best = &p;
    }
    return best;
}

bool isSpotify(const Player &player) {
    return player.spotifyWeb || player.service.mid(kPrefix.size()).startsWith(QLatin1String("spotify"));
}

QString track(const Player &player) {
    const QString artists = player.artists.join(QStringLiteral(", "));
    QString text = artists.isEmpty() ? player.title : player.title + QStringLiteral(" · ") + artists;
    // A tag, not a paragraph.
    if (text.size() > 48)
        text = text.left(47).trimmed() + QChar(0x2026);
    return text;
}

QString line(const Player *player, const QString &mode) {
    if (!player || mode == QLatin1String("off") || mode.isEmpty())
        return {};
    if (mode == QLatin1String("generic"))
        return QStringLiteral("🎵 ") + QCoreApplication::translate("Status", "Listening to music");
    return QStringLiteral("🎵 ") + track(*player);
}

}  // namespace music

MusicWatcher::MusicWatcher(QObject *parent) : QObject(parent) {
    // Some players (Spotify among them) don't always say when they pause:
    // a look every few seconds catches it.
    m_poll.setInterval(3000);
    connect(&m_poll, &QTimer::timeout, this, &MusicWatcher::refresh);
}

void MusicWatcher::start() {
    if (m_started)
        return;
    m_started = true;
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected())
        return;
    // Any player's change, and players coming and going.
    bus.connect(QString(), music::kPath, music::kProperties, QStringLiteral("PropertiesChanged"), this, SLOT(refresh()));
    bus.connect(QStringLiteral("org.freedesktop.DBus"), QStringLiteral("/org/freedesktop/DBus"), QStringLiteral("org.freedesktop.DBus"),
                QStringLiteral("NameOwnerChanged"), this, SLOT(refresh()));
    m_poll.start();
    refresh();
}

void MusicWatcher::refresh() {
    QDBusConnection bus = QDBusConnection::sessionBus();
    QList<music::Player> players;
    const QDBusReply<QStringList> names = bus.interface()->registeredServiceNames();
    for (const QString &service : names.value()) {
        if (!service.startsWith(music::kPrefix))
            continue;
        QDBusMessage get = QDBusMessage::createMethodCall(service, music::kPath, music::kProperties, QStringLiteral("GetAll"));
        get << music::kPlayer;
        // Short: a hung player must not hold up the camera's control socket.
        const QDBusMessage reply = bus.call(get, QDBus::Block, 300);
        if (reply.type() != QDBusMessage::ReplyMessage || reply.arguments().isEmpty())
            continue;
        QVariantMap props;
        reply.arguments().first().value<QDBusArgument>() >> props;
        music::Player p;
        p.service = service;
        p.status = props.value(QStringLiteral("PlaybackStatus")).toString();
        QVariantMap meta;
        const QVariant metaValue = props.value(QStringLiteral("Metadata"));
        if (metaValue.canConvert<QDBusArgument>())
            metaValue.value<QDBusArgument>() >> meta;
        else
            meta = metaValue.toMap();
        p.title = meta.value(QStringLiteral("xesam:title")).toString().simplified();
        for (const QString &a : meta.value(QStringLiteral("xesam:artist")).toStringList())
            if (!a.trimmed().isEmpty())
                p.artists << a.simplified();
        p.album = meta.value(QStringLiteral("xesam:album")).toString().simplified();
        p.artUrl = meta.value(QStringLiteral("mpris:artUrl")).toString();
        // Spotify's app gives its covers under an address that redirects.
        p.artUrl.replace(QStringLiteral("https://open.spotify.com/image/"), QStringLiteral("https://i.scdn.co/image/"));
        p.lengthMs = meta.value(QStringLiteral("mpris:length")).toLongLong() / 1000;
        if (props.contains(QStringLiteral("Position")))
            p.positionMs = props.value(QStringLiteral("Position")).toLongLong() / 1000;
        players << p;
    }
    // A browser playing: is it the Spotify web app? Asked only then.
    QList<QPair<QString, QString>> wins;
    bool asked = false;
    for (music::Player &p : players) {
        if (music::isMusicApp(p.service) || p.status != QLatin1String("Playing"))
            continue;
        if (!asked) {
            wins = music::windows();
            asked = true;
        }
        for (const auto &w : wins)
            if (music::isSpotifyWindow(w.first, w.second, p.title))
                p.spotifyWeb = true;
    }
    m_readAtMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    for (const music::Player &p : players)
        if (!p.artUrl.isEmpty() && p.status == QLatin1String("Playing"))
            loadArt(p.artUrl);
    setPlayers(players);
}

void MusicWatcher::loadArt(const QString &url) {
    if (m_art.contains(url) || m_loading.contains(url))
        return;
    const QUrl u(url);
    if (u.isLocalFile()) {
        // The browser's copy is replaced with the next song: read it now.
        // It may not be written yet: a failed read is tried again on the
        // next look, never remembered.
        const QImage image(u.toLocalFile());
        if (!image.isNull())
            setArt(url, image.convertToFormat(QImage::Format_ARGB32_Premultiplied));
        return;
    }
    if (u.scheme() != QLatin1String("https"))
        return;
    if (!m_net)
        m_net = new QNetworkAccessManager(this);
    m_loading.insert(url);
    QNetworkRequest request(u);
    request.setTransferTimeout(5000);
    QNetworkReply *reply = m_net->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, url] {
        reply->deleteLater();
        m_loading.remove(url);
        QImage image;
        if (reply->error() == QNetworkReply::NoError)
            image.loadFromData(reply->read(4 << 20));
        // A failed download is tried again on the next look.
        if (!image.isNull())
            setArt(url, image.convertToFormat(QImage::Format_ARGB32_Premultiplied));
    });
}

void MusicWatcher::setArt(const QString &url, const QImage &art) {
    // Only the covers of the players there now are kept.
    for (auto it = m_art.begin(); it != m_art.end();) {
        bool used = it.key() == url;
        for (const music::Player &p : m_players)
            used = used || p.artUrl == it.key();
        it = used ? std::next(it) : m_art.erase(it);
    }
    m_art.insert(url, art);
    emit changed();
}

void MusicWatcher::setPlayers(const QList<music::Player> &players) {
    if (players != m_players) {
        m_players = players;
        emit changed();
    }
}

void MusicWatcher::pause(const QString &service) {
    emit commanded(QStringLiteral("pause"), service);
    if (!m_started)
        return;
    QDBusConnection::sessionBus().call(QDBusMessage::createMethodCall(service, music::kPath, music::kPlayer, QStringLiteral("Pause")),
                                       QDBus::NoBlock);
}

void MusicWatcher::play(const QString &service) {
    emit commanded(QStringLiteral("play"), service);
    if (!m_started)
        return;
    QDBusConnection::sessionBus().call(QDBusMessage::createMethodCall(service, music::kPath, music::kPlayer, QStringLiteral("Play")),
                                       QDBus::NoBlock);
}
