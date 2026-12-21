#pragma once

#include <QHash>
#include <QImage>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QSet>
#include <QTimer>

class QNetworkAccessManager;

// What a music app is playing, read from the desktop's media bus (MPRIS):
// Spotify, or any other player that announces itself there.
namespace music {

struct Player {
    QString service;  // "org.mpris.MediaPlayer2.spotify"
    QString status;   // "Playing", "Paused" or "Stopped"
    QString title;
    QStringList artists;
    QString album;
    QString artUrl;          // file://, or https:// (the Spotify app)
    qint64 lengthMs = 0;     // 0: unknown
    qint64 positionMs = -1;  // where it was when read; -1: unknown
    // A browser playing the Spotify web app (its window shows this song),
    // not some other tab.
    bool spotifyWeb = false;

    bool operator==(const Player &) const = default;
};

// Browsers and call apps announce videos and calls there too: those are
// left out, since a call shouldn't read out what a tab is playing.
bool isMusicApp(const QString &service);

// Whether a window title is the Spotify web app playing `title`:
// "AFRIKA • Shaw" for "AFRIKA".
bool isSpotifyWindow(const QString &windowClass, const QString &windowTitle, const QString &title);

// The one to show: a playing music app, Spotify first. Null if none plays.
const Player *pick(const QList<Player> &players);

// Whether it's Spotify, the app or the web app: the card shows its mark.
bool isSpotify(const Player &player);

// "Song · Artist", or the song alone; empty for none.
QString track(const Player &player);

// The status tag, translated: "🎵 Song · Artist" for "track",
// "🎵 Listening to music" for "generic"; empty for "off" or no player.
QString line(const Player *player, const QString &mode);

// What the now-playing card shows. Empty title: no card.
struct NowPlaying {
    QString title;
    QString artist;
    QImage art;              // the cover, or null for none yet
    bool spotify = false;
    qint64 lengthMs = 0;
    qint64 positionMs = -1;  // at `readAtMs` (steady clock), while playing
    qint64 readAtMs = 0;

    bool operator==(const NowPlaying &o) const {
        return title == o.title && artist == o.artist && art.cacheKey() == o.art.cacheKey() && spotify == o.spotify
               && lengthMs == o.lengthMs && positionMs == o.positionMs && readAtMs == o.readAtMs;
    }
};

}  // namespace music

// Watches the media bus, and tells when what's playing changes. Pauses and
// plays a player for the "pause during calls" setting.
class MusicWatcher : public QObject {
    Q_OBJECT

public:
    explicit MusicWatcher(QObject *parent = nullptr);

    // Starts watching; without a session bus it stays quiet.
    void start();
    QList<music::Player> players() const { return m_players; }
    // A player's cover, once loaded (null until then, or if there's none).
    QImage art(const QString &url) const { return m_art.value(url); }
    // When the players were last read: std::chrono::steady_clock, in ms.
    qint64 readAtMs() const { return m_readAtMs; }
    void pause(const QString &service);
    void play(const QString &service);
    // What refresh() found; the tests set it directly.
    void setPlayers(const QList<music::Player> &players);
    void setArt(const QString &url, const QImage &art);
    // Loads a playing player's cover, unless it's loaded or on its way.
    void loadCover(const music::Player &player) { loadArt(player.artUrl); }

signals:
    void changed();
    // A pause or play was sent: "pause" or "play", and to whom.
    void commanded(const QString &action, const QString &service);

private slots:
    void refresh();

private:
    void loadArt(const QString &url);

    QList<music::Player> m_players;
    QHash<QString, QImage> m_art;
    QSet<QString> m_loading;
    QNetworkAccessManager *m_net = nullptr;
    qint64 m_readAtMs = 0;
    QTimer m_poll;
    bool m_started = false;
};
