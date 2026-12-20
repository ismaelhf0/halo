#pragma once

#include <QImage>
#include <QPointer>
#include <QQuickItem>

// Shows the preview's frames, scaled to fit and centered. It uploads each
// frame as a texture rather than painting it, so a 720p feed at 30 fps costs
// the GUI thread almost nothing.
class FeedView : public QQuickItem {
    Q_OBJECT
    // Any object with a frameReady() signal and a thread-safe
    // Q_INVOKABLE QImage takeFrame(): the Backend.
    Q_PROPERTY(QObject *source READ source WRITE setSource NOTIFY sourceChanged)

public:
    explicit FeedView(QQuickItem *parent = nullptr);

    QObject *source() const { return m_source; }
    void setSource(QObject *source);

signals:
    void sourceChanged();

protected:
    QSGNode *updatePaintNode(QSGNode *old, UpdatePaintNodeData *) override;

private:
    QPointer<QObject> m_source;
    QImage m_frame;
};
