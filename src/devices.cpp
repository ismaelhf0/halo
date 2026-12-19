#include "devices.h"

#include <QDir>

#include <linux/videodev2.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>

namespace devices {

QList<Node> scan() {
    QList<Node> nodes;
    QStringList names = QDir(QStringLiteral("/dev")).entryList({QStringLiteral("video*")}, QDir::System);
    // video2 before video10.
    std::sort(names.begin(), names.end(), [](const QString &a, const QString &b) {
        return a.mid(5).toInt() < b.mid(5).toInt();
    });
    for (const QString &name : names) {
        const QString path = QStringLiteral("/dev/") + name;
        // Opening a V4L2 node doesn't start a stream or turn on a camera
        // light; QUERYCAP is safe on a camera another app is using.
        const int fd = ::open(path.toLocal8Bit().constData(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0)
            continue;
        v4l2_capability cap{};
        if (ioctl(fd, VIDIOC_QUERYCAP, &cap) == 0) {
            const quint32 caps = (cap.capabilities & V4L2_CAP_DEVICE_CAPS) ? cap.device_caps : cap.capabilities;
            Node node;
            node.path = path;
            node.card = QString::fromUtf8(reinterpret_cast<const char *>(cap.card)).trimmed();
            node.driver = QString::fromUtf8(reinterpret_cast<const char *>(cap.driver)).trimmed();
            node.capture = caps & (V4L2_CAP_VIDEO_CAPTURE | V4L2_CAP_VIDEO_CAPTURE_MPLANE);
            node.m2m = caps & (V4L2_CAP_VIDEO_M2M | V4L2_CAP_VIDEO_M2M_MPLANE);
            nodes << node;
        }
        ::close(fd);
    }
    return nodes;
}

bool isLoopback(const Node &node) {
    return node.driver.contains(QLatin1String("loopback"), Qt::CaseInsensitive);
}

QString pickCamera(const QList<Node> &nodes, const QString &wanted) {
    for (const Node &n : nodes)
        if (!wanted.isEmpty() && n.path == wanted)
            return n.path;
    auto real = [](const Node &n) { return n.capture && !n.m2m && !isLoopback(n); };
    for (const Node &n : nodes)
        if (real(n) && (n.driver == QLatin1String("apple-isp") || n.card.contains(QLatin1String("FaceTime"))))
            return n.path;
    for (const Node &n : nodes)
        if (real(n))
            return n.path;
    return {};
}

QString pickOutput(const QList<Node> &nodes, const QString &label, const QString &wanted) {
    for (const Node &n : nodes)
        if (isLoopback(n) && !wanted.isEmpty() && n.path == wanted)
            return n.path;
    // Never "the first loopback": another app's virtual camera has its own
    // writer, and two writers on one device show a flickering mix of both.
    for (const Node &n : nodes)
        if (isLoopback(n) && n.card == label)
            return n.path;
    return {};
}

}  // namespace devices
