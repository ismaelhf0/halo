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

namespace {

// Spotify's mark: a green disc with three curved lines.
void spotifyMark(QPainter &p, const QRectF &box) {
    const double d = box.width();
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0x1D, 0xB9, 0x54));
    p.drawEllipse(box);
    struct Wave { double y, half, width, lift; };
    const Wave waves[] = {{0.36, 0.31, 0.105, 0.085}, {0.53, 0.27, 0.085, 0.07}, {0.68, 0.23, 0.07, 0.055}};
    for (const Wave &w : waves) {
        QPen pen(QColor(0x12, 0x12, 0x12), w.width * d, Qt::SolidLine, Qt::RoundCap);
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);
        const double cx = box.center().x(), y = box.top() + w.y * d;
        QPainterPath path;
        path.moveTo(cx - w.half * d, y + 0.02 * d);
        path.quadTo(cx - 0.02 * d, y - w.lift * d, cx + w.half * d, y + 0.06 * d);
        p.drawPath(path);
    }
}

}  // namespace

Layer nowPlaying(const QString &title, const QString &artist, const QImage &art, bool spotify, double progress, Corner corner,
                 cv::Size frame, bool flip, double scale, int push, bool column) {
    if (title.trimmed().isEmpty() || frame.empty())
        return {};
    // 1 at 720p and the default size; a card never outgrows the frame.
    double u = frame.height / 720.0 * scale;
    if (column)
        u = std::min(u, frame.height * 0.85 / 400.0);
    else
        u = std::min(u, frame.height * 0.45 / 196.0);
    const int margin = std::max(8, frame.height / 30);
    const int pad = std::max(6, int(std::lround(14 * u)));
    const int cover = std::max(32, int(std::lround((column ? 240 : 168) * u)));
    const QFont titleFont = textFont(std::max(10, int(std::lround((column ? 26 : 30) * u))), QFont::Bold);
    const QFont artistFont = textFont(std::max(9, int(std::lround((column ? 20 : 22) * u))), QFont::Normal);
    const QFontMetrics tm(titleFont), am(artistFont);
    const int mark = artistFont.pixelSize();
    const int markGap = mark / 2;
    const bool bar = progress >= 0;
    const int barH = std::max(2, int(std::lround(5 * u)));
    const int textH = tm.height() + am.height() + (bar ? pad + barH : 0);

    // Row: the cover, then the words beside it. Column: the cover, then
    // the words under it, as wide as the cover.
    int textW;
    if (column) {
        textW = cover;
    } else {
        const int maxText = std::max(int(120 * u), int(frame.width * 0.42) - cover - 3 * pad);
        textW = std::clamp(std::max(tm.horizontalAdvance(title), am.horizontalAdvance(artist) + mark + markGap), int(170 * u), maxText);
    }
    const QString shownTitle = tm.elidedText(title, Qt::ElideRight, textW);
    const QString shownArtist = am.elidedText(artist, Qt::ElideRight, textW - mark - markGap);
    const int cardW = column ? cover + 2 * pad : pad + cover + pad + textW + pad;
    const int cardH = column ? pad + cover + pad + textH + pad : cover + 2 * pad;

    QImage image(cardW, cardH, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter p(&image);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::TextAntialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    const double radius = 18 * u;
    {
        QPainterPath card;
        card.addRoundedRect(QRectF(0, 0, cardW, cardH), radius, radius);
        p.fillPath(card, QColor(14, 14, 14, 205));
    }

    // The cover, rounded; a note on grey while it loads.
    const QRectF coverBox(pad, pad, cover, cover);
    {
        QPainterPath clip;
        clip.addRoundedRect(coverBox, radius * 0.6, radius * 0.6);
        p.save();
        p.setClipPath(clip);
        if (!art.isNull()) {
            p.drawImage(coverBox, art.scaled(cover, cover, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation));
        } else {
            p.fillRect(coverBox, QColor(60, 60, 60));
            p.setPen(QColor(200, 200, 200));
            p.setFont(textFont(cover / 2, QFont::Normal));
            p.drawText(coverBox, Qt::AlignCenter, QStringLiteral("♪"));
        }
        p.restore();
    }

    const int x = column ? pad : pad + cover + pad;
    int y = column ? pad + cover + pad : (cardH - textH) / 2;
    p.setFont(titleFont);
    p.setPen(Qt::white);
    p.drawText(QRect(x, y, textW, tm.height()), Qt::AlignVCenter | Qt::AlignLeft, shownTitle);
    y += tm.height();
    const QRectF markBox(x, y + (am.height() - mark) / 2.0, mark, mark);
    if (spotify) {
        spotifyMark(p, markBox);
    } else {
        p.setPen(QColor(200, 200, 200));
        p.setFont(textFont(mark, QFont::Bold));
        p.drawText(markBox, Qt::AlignCenter, QStringLiteral("♪"));
    }
    p.setFont(artistFont);
    p.setPen(QColor(200, 200, 200));
    p.drawText(QRect(x + mark + markGap, y, textW - mark - markGap, am.height()), Qt::AlignVCenter | Qt::AlignLeft, shownArtist);
    y += am.height() + pad;
    if (bar) {
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(255, 255, 255, 60));
        p.drawRoundedRect(QRectF(x, y, textW, barH), barH / 2.0, barH / 2.0);
        p.setBrush(spotify ? QColor(0x1D, 0xB9, 0x54) : QColor(255, 255, 255));
        p.drawRoundedRect(QRectF(x, y, std::clamp(progress, 0.0, 1.0) * textW, barH), barH / 2.0, barH / 2.0);
    }
    p.end();

    const bool top = corner == Corner::TopLeft || corner == Corner::TopRight;
    const bool left = corner == Corner::TopLeft || corner == Corner::BottomLeft;
    const cv::Point at(left ? margin : frame.width - cardW - margin,
                       top ? margin + push : frame.height - cardH - margin - push);
    return {toMat(image, flip), at};
}

Layer todoList(const QString &title, const QList<TodoRow> &rows, Corner corner, cv::Size frame, const QColor &accent,
               bool flip, double scale, int push) {
    if (rows.isEmpty() || frame.empty())
        return {};
    // 1 at 720p and the default size. A long list shrinks to fit the
    // frame's height rather than run off it.
    double u = frame.height / 720.0 * scale;
    const int margin = std::max(8, frame.height / 30);
    auto rowsHeight = [&](double unit) {
        return (14 + 30 + 8 + rows.size() * 34 + 14) * unit;
    };
    u = std::min(u, (frame.height - 2 * margin - push) / std::max(1.0, rowsHeight(1.0)));
    if (u <= 0.05)
        return {};
    const int pad = std::max(6, int(std::lround(16 * u)));
    const QFont titleFont = textFont(std::max(9, int(std::lround(20 * u))), QFont::Bold);
    const QFont itemFont = textFont(std::max(9, int(std::lround(22 * u))), QFont::Normal);
    QFont doneFont = itemFont;
    doneFont.setStrikeOut(true);
    QFont currentFont = itemFont;
    currentFont.setWeight(QFont::Bold);
    const QFontMetrics tm(titleFont), im(currentFont);
    const int rowH = std::max(im.height(), int(std::lround(34 * u)));
    const int box = int(std::lround(im.height() * 0.72));
    const int gap = int(std::lround(10 * u));

    int done = 0;
    int widest = 0;
    for (const TodoRow &r : rows) {
        done += r.done;
        widest = std::max(widest, im.horizontalAdvance(r.text));
    }
    const QString heading = QStringLiteral("%1  %2/%3").arg(title).arg(done).arg(rows.size());
    const int maxText = std::max(int(140 * u), int(frame.width * 0.36));
    const int textW = std::clamp(std::max(widest, tm.horizontalAdvance(heading) - box - gap), int(160 * u), maxText);
    const int cardW = pad + box + gap + textW + pad;
    const int cardH = pad + tm.height() + int(std::lround(8 * u)) + rowH * int(rows.size()) + pad;

    QImage image(cardW, cardH, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter p(&image);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::TextAntialiasing);
    {
        QPainterPath card;
        const double radius = 18 * u;
        card.addRoundedRect(QRectF(0, 0, cardW, cardH), radius, radius);
        p.fillPath(card, QColor(14, 14, 14, 205));
    }
    p.setFont(titleFont);
    p.setPen(QColor(200, 200, 200));
    p.drawText(QRect(pad, pad, cardW - 2 * pad, tm.height()), Qt::AlignVCenter | Qt::AlignLeft,
               tm.elidedText(heading, Qt::ElideRight, cardW - 2 * pad));

    int y = pad + tm.height() + int(std::lround(8 * u));
    const double line = std::max(1.5, 2.2 * u);
    for (const TodoRow &r : rows) {
        const QRectF check(pad, y + (rowH - box) / 2.0, box, box);
        if (r.done) {
            // A filled circle with a tick.
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(255, 255, 255, 110));
            p.drawEllipse(check);
            QPainterPath tick;
            tick.moveTo(check.left() + box * 0.27, check.top() + box * 0.52);
            tick.lineTo(check.left() + box * 0.44, check.top() + box * 0.69);
            tick.lineTo(check.left() + box * 0.74, check.top() + box * 0.34);
            p.setPen(QPen(QColor(14, 14, 14), line * 1.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.setBrush(Qt::NoBrush);
            p.drawPath(tick);
        } else {
            // An empty ring; the task being worked on, filled with the accent.
            p.setBrush(r.current ? QBrush(accent) : QBrush(Qt::NoBrush));
            p.setPen(QPen(r.current ? accent : QColor(255, 255, 255, 200), line));
            p.drawEllipse(check.adjusted(line / 2, line / 2, -line / 2, -line / 2));
        }
        const QFont &font = r.done ? doneFont : r.current ? currentFont : itemFont;
        p.setFont(font);
        p.setPen(r.done ? QColor(255, 255, 255, 120) : Qt::white);
        p.drawText(QRect(pad + box + gap, y, textW, rowH), Qt::AlignVCenter | Qt::AlignLeft,
                   QFontMetrics(font).elidedText(r.text, Qt::ElideRight, textW));
        y += rowH;
    }
    p.end();

    const bool top = corner == Corner::TopLeft || corner == Corner::TopRight;
    const bool left = corner == Corner::TopLeft || corner == Corner::BottomLeft;
    const cv::Point at(left ? margin : frame.width - cardW - margin,
                       top ? margin + push : frame.height - cardH - margin - push);
    return {toMat(image, flip), at};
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
