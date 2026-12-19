#pragma once

#include <QList>
#include <QString>

// Finds the real camera and the virtual one among the /dev/video* nodes.
// The Mac's camera has a dozen video nodes beside it (ProRes, JPEG, the
// scaler), all memory-to-memory codecs, so "the first video device" is
// never the right answer.
namespace devices {

struct Node {
    QString path;     // /dev/video0
    QString card;     // "apple-isp", "FaceTime HD Camera"
    QString driver;   // "apple-isp", "v4l2 loopback"
    bool capture = false;  // can be read as a webcam
    bool m2m = false;      // a codec or scaler, not a camera
};

// Every /dev/video* node, asked with VIDIOC_QUERYCAP. Nodes that can't be
// opened (another user's, or busy in a way that refuses even that) are left
// out.
QList<Node> scan();

bool isLoopback(const Node &node);

// The camera to read: `wanted` when it names an existing node, otherwise the
// Mac's camera, otherwise the first real capture device. Empty if none.
QString pickCamera(const QList<Node> &nodes, const QString &wanted = QString());

// The v4l2loopback node to write: `wanted` when it names one, otherwise the
// one whose card is `label`. Empty if none: it never takes a loopback that
// belongs to another app.
QString pickOutput(const QList<Node> &nodes, const QString &label, const QString &wanted = QString());

}  // namespace devices
