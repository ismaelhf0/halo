#include "feedview.h"

#include <QQuickWindow>
#include <QSGSimpleTextureNode>

FeedView::FeedView(QQuickItem *parent) : QQuickItem(parent) {
    setFlag(ItemHasContents, true);
}

void FeedView::setSource(QObject *source) {
    if (m_source == source)
        return;
    if (m_source)
        disconnect(m_source, nullptr, this, nullptr);
    m_source = source;
    if (m_source)
        connect(m_source, SIGNAL(frameReady()), this, SLOT(update()));
    emit sourceChanged();
    update();
}

QSGNode *FeedView::updatePaintNode(QSGNode *old, UpdatePaintNodeData *) {
    // This runs on the render thread while the GUI thread waits for it, so it
    // only calls takeFrame(), which is safe from any thread, and emits nothing.
    QImage fresh;
    if (m_source)
        QMetaObject::invokeMethod(m_source, "takeFrame", Qt::DirectConnection, Q_RETURN_ARG(QImage, fresh));
    if (!fresh.isNull())
        m_frame = fresh;

    auto *node = static_cast<QSGSimpleTextureNode *>(old);
    if (m_frame.isNull() || width() <= 0 || height() <= 0) {
        delete node;
        return nullptr;
    }
    if (!node) {
        node = new QSGSimpleTextureNode;
        node->setOwnsTexture(true);
        node->setFiltering(QSGTexture::Linear);
        node->setTexture(window()->createTextureFromImage(m_frame));
    } else if (!fresh.isNull()) {
        node->setTexture(window()->createTextureFromImage(m_frame));
    }
    const QSizeF fitted = QSizeF(m_frame.size()).scaled(size(), Qt::KeepAspectRatio);
    node->setRect(QRectF(QPointF((width() - fitted.width()) / 2, (height() - fitted.height()) / 2), fitted));
    return node;
}
