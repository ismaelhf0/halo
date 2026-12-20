#include "overlay.h"

#include <QFont>
#include <QFontMetrics>
#include <QImage>
#include <QPainter>
#include <QPainterPath>

#include <opencv2/imgproc.hpp>

#include <cmath>

namespace overlay {

QString styleName(Style style) {
    switch (style) {
    case Style::Pill: return QStringLiteral("pill");
    case Style::Band: return QStringLiteral("band");
    case Style::Neon: return QStringLiteral("neon");
    }
    return QStringLiteral("pill");
}

Style styleFromName(const QString &name, bool *ok) {
    const QString n = name.trimmed().toLower();
    if (ok)
        *ok = true;
    if (n == QLatin1String("pill"))
        return Style::Pill;
    if (n == QLatin1String("band"))
        return Style::Band;
    if (n == QLatin1String("neon"))
        return Style::Neon;
    if (ok)
        *ok = false;
    return Style::Pill;
}

QString cornerName(Corner corner) {
    switch (corner) {
    case Corner::TopLeft: return QStringLiteral("top-left");
    case Corner::TopRight: return QStringLiteral("top-right");
    case Corner::BottomLeft: return QStringLiteral("bottom-left");
    case Corner::BottomRight: return QStringLiteral("bottom-right");
    }
    return QStringLiteral("bottom-left");
}

Corner cornerFromName(const QString &name, bool *ok) {
    const QString n = name.trimmed().toLower().replace('_', '-');
    if (ok)
        *ok = true;
    if (n == QLatin1String("top-left"))
        return Corner::TopLeft;
    if (n == QLatin1String("top-right"))
        return Corner::TopRight;
    if (n == QLatin1String("bottom-left"))
        return Corner::BottomLeft;
    if (n == QLatin1String("bottom-right"))
        return Corner::BottomRight;
    if (ok)
        *ok = false;
    return Corner::BottomLeft;
}

namespace {

QFont textFont(int pixelSize, QFont::Weight weight) {
    QFont font;
    font.setPixelSize(pixelSize);
    font.setWeight(weight);
    font.setHintingPreference(QFont::PreferNoHinting);
    return font;
}

// A QImage drawn into, handed over as a cv::Mat that owns a copy.
cv::Mat toMat(const QImage &image, bool flip) {
    const cv::Mat view(image.height(), image.width(), CV_8UC4, const_cast<uchar *>(image.constBits()), size_t(image.bytesPerLine()));
    cv::Mat out;
    if (flip)
        cv::flip(view, out, 1);
    else
        out = view.clone();
    return out;
}

}  // namespace

Layer tag(const QString &text, Style style, Corner corner, cv::Size frame, const QColor &accent, bool flip, double scale) {
    if (text.trimmed().isEmpty() || frame.empty())
        return {};
    const int px = std::max(10, int(std::lround(frame.height / 24.0 * scale)));
    const QFont font = textFont(px, QFont::DemiBold);
    const QFontMetrics metrics(font);
    const int margin = std::max(8, frame.height / 30);
    const int padX = px * 3 / 4, padY = px * 2 / 5;
    // Never wider than most of the frame; a long custom status is elided.
    const int maxText = frame.width - 2 * margin - 2 * padX;
    const QString shown = metrics.elidedText(text, Qt::ElideRight, maxText);
    const int textW = metrics.horizontalAdvance(shown);
    const int h = metrics.height() + 2 * padY;
    const bool top = corner == Corner::TopLeft || corner == Corner::TopRight;
    const bool left = corner == Corner::TopLeft || corner == Corner::BottomLeft;

    QImage image;
    cv::Point at;
    if (style == Style::Band) {
        // A lower-third: the full width, a bar of the accent at the edge.
        image = QImage(frame.width, h, QImage::Format_ARGB32_Premultiplied);
        at = cv::Point(0, top ? margin : frame.height - h - margin);
    } else {
        const int glow = style == Style::Neon ? px / 2 : 0;
        image = QImage(textW + 2 * padX + 2 * glow, h + 2 * glow, QImage::Format_ARGB32_Premultiplied);
        at = cv::Point(left ? margin : frame.width - image.width() - margin,
                       top ? margin : frame.height - image.height() - margin);
    }
    image.fill(Qt::transparent);

    QPainter p(&image);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::TextAntialiasing);
    p.setFont(font);

    switch (style) {
    case Style::Pill: {
        QPainterPath path;
        path.addRoundedRect(QRectF(0, 0, image.width(), image.height()), h / 2.0, h / 2.0);
        p.fillPath(path, QColor(0, 0, 0, 150));
        p.setPen(Qt::white);
        p.drawText(QRect(padX, 0, textW, h), Qt::AlignVCenter | Qt::AlignLeft, shown);
        break;
    }
    case Style::Band: {
        const int bar = std::max(4, px / 5);
        const int bandW = std::min(frame.width, textW + 2 * padX + bar + margin);
        const int x0 = left ? 0 : frame.width - bandW;
        p.fillRect(QRect(x0, 0, bandW, h), QColor(0, 0, 0, 165));
        p.fillRect(QRect(left ? 0 : frame.width - bar, 0, bar, h), accent);
        p.setPen(Qt::white);
        p.drawText(QRect(left ? bar + padX : x0 + padX, 0, textW, h), Qt::AlignVCenter | Qt::AlignLeft, shown);
        break;
    }
    case Style::Neon: {
        // The text in the accent, blurred into a glow, with crisp text over it.
        const int glow = px / 2;
        QImage halo(image.size(), QImage::Format_ARGB32_Premultiplied);
        halo.fill(Qt::transparent);
        {
            QPainter g(&halo);
            g.setRenderHint(QPainter::TextAntialiasing);
            g.setFont(font);
            g.setPen(accent);
            g.drawText(QRect(padX + glow, glow, textW, h), Qt::AlignVCenter | Qt::AlignLeft, shown);
        }
        cv::Mat haloMat(halo.height(), halo.width(), CV_8UC4, halo.bits(), size_t(halo.bytesPerLine()));
        cv::GaussianBlur(haloMat, haloMat, cv::Size(0, 0), glow / 3.0);
        // Stacked, the soft glow becomes a bright one.
        for (int i = 0; i < 4; ++i)
            p.drawImage(0, 0, halo);
        p.setPen(QColor(255, 255, 255));
        p.drawText(QRect(padX + glow, glow, textW, h), Qt::AlignVCenter | Qt::AlignLeft, shown);
        break;
    }
    }
    p.end();
    return {toMat(image, flip), at};
}

Layer away(const QString &title, const QString &detail, cv::Size frame, bool flip, double scale) {
    if (frame.empty())
        return {};
    const QFont big = textFont(std::max(14, int(std::lround(frame.height / 12.0 * scale))), QFont::Bold);
    const QFont small = textFont(std::max(10, int(std::lround(frame.height / 30.0 * scale))), QFont::Normal);
    const QFontMetrics bm(big), sm(small);
    const int gap = big.pixelSize() / 3;
    const int w = std::min(frame.width, std::max(bm.horizontalAdvance(title), sm.horizontalAdvance(detail)) + big.pixelSize());
    const int h = bm.height() + (detail.isEmpty() ? 0 : gap + sm.height());

    QImage image(w, h, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter p(&image);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::TextAntialiasing);
    p.setFont(big);
    p.setPen(Qt::white);
    p.drawText(QRect(0, 0, w, bm.height()), Qt::AlignCenter, bm.elidedText(title, Qt::ElideRight, w));
    if (!detail.isEmpty()) {
        p.setFont(small);
        p.setPen(QColor(220, 220, 220));
        p.drawText(QRect(0, bm.height() + gap, w, sm.height()), Qt::AlignCenter, sm.elidedText(detail, Qt::ElideRight, w));
    }
    p.end();
    return {toMat(image, flip), cv::Point((frame.width - w) / 2, (frame.height - h) / 2)};
}

void blend(cv::Mat &bgr, const Layer &layer) {
    blend(bgr, layer, 1.0f, {0, 0});
}

void blend(cv::Mat &bgr, const Layer &layer, float opacity, cv::Point shift) {
    if (layer.empty() || bgr.empty() || opacity <= 0.004f)
        return;
    const cv::Point at = layer.at + shift;
    const cv::Rect area = cv::Rect(at, layer.bgra.size()) & cv::Rect(0, 0, bgr.cols, bgr.rows);
    if (area.empty())
        return;
    const cv::Point offset = area.tl() - at;
    if (opacity < 0.996f) {
        // Premultiplied, so fading scales every channel, alpha included.
        const int o = int(std::lround(opacity * 256));
        for (int y = 0; y < area.height; ++y) {
            uchar *d = bgr.ptr<uchar>(area.y + y) + area.x * 3;
            const uchar *s = layer.bgra.ptr<uchar>(offset.y + y) + offset.x * 4;
            for (int x = 0; x < area.width; ++x, d += 3, s += 4) {
                const int a = (s[3] * o) >> 8;
                if (a == 0)
                    continue;
                const int keep = 255 - a;
                d[0] = uchar(std::min(255, ((s[0] * o) >> 8) + (d[0] * keep + 127) / 255));
                d[1] = uchar(std::min(255, ((s[1] * o) >> 8) + (d[1] * keep + 127) / 255));
                d[2] = uchar(std::min(255, ((s[2] * o) >> 8) + (d[2] * keep + 127) / 255));
            }
        }
        return;
    }
    for (int y = 0; y < area.height; ++y) {
        uchar *d = bgr.ptr<uchar>(area.y + y) + area.x * 3;
        const uchar *s = layer.bgra.ptr<uchar>(offset.y + y) + offset.x * 4;
        for (int x = 0; x < area.width; ++x, d += 3, s += 4) {
            const int a = s[3];
            if (a == 0)
                continue;
            // Premultiplied: out = src + dst * (1 - alpha).
            const int keep = 255 - a;
            d[0] = uchar(s[0] + (d[0] * keep + 127) / 255);
            d[1] = uchar(s[1] + (d[1] * keep + 127) / 255);
            d[2] = uchar(s[2] + (d[2] * keep + 127) / 255);
        }
    }
}

}  // namespace overlay
