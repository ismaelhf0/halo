#include "card.h"

#include "effects.h"

#include <QFont>
#include <QImage>
#include <QPainter>

#include <opencv2/imgproc.hpp>

namespace card {

cv::Mat render(cv::Size size, const cv::Mat &lastFrame, const QString &title, const QString &detail) {
    cv::Mat bgr;
    if (!lastFrame.empty() && lastFrame.size() == size) {
        effects::blurBackground(lastFrame, 60, bgr);
        bgr.convertTo(bgr, -1, 0.45, 0);  // dim, so the text reads on any room
    } else {
        bgr = cv::Mat(size, CV_8UC3, cv::Scalar(26, 22, 22));
    }

    // QPainter draws on an RGB image that shares the Mat's memory; BGR and
    // RGB swap red and blue, which white text doesn't mind.
    QImage image(bgr.data, bgr.cols, bgr.rows, int(bgr.step), QImage::Format_RGB888);
    QPainter p(&image);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::TextAntialiasing);

    QFont big;
    big.setPixelSize(std::max(16, size.height / 18));
    big.setWeight(QFont::DemiBold);
    QFont small = big;
    small.setPixelSize(std::max(12, size.height / 34));
    small.setWeight(QFont::Normal);

    const QRect area(0, 0, size.width, size.height);
    const int gap = big.pixelSize() / 2;
    p.setPen(QColor(240, 240, 240));
    p.setFont(big);
    p.drawText(area.adjusted(0, 0, 0, detail.isEmpty() ? 0 : -gap - small.pixelSize()), Qt::AlignCenter, title);
    if (!detail.isEmpty()) {
        p.setFont(small);
        p.setPen(QColor(200, 200, 200));
        p.drawText(area.adjusted(0, big.pixelSize() + gap, 0, 0), Qt::AlignCenter, detail);
    }
    p.end();
    return bgr;
}

}  // namespace card
