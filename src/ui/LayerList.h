#pragma once

#include "document/Document.h"
#include "document/LayerEffects.h"

#include <QAbstractListModel>
#include <QHash>
#include <QListView>
#include <QPixmap>
#include <QPointer>
#include <QSet>
#include <QStyledItemDelegate>

namespace pe {

class EditorSession;

// The kinds of layer the panel's funnel narrows the list to (LayerSearchControls.swift, LayerType).
enum class LayerKind { Image, Shape, Text, Folder, Adjustment, Selected };
LayerKind layerKind(const Layer& layer);

// The rows of the Layers panel, top layer first: folders' contents indented under them, collapsed folders closed,
// narrowed by the search text and type filter (EditorSession.filteredLayerRows).
class LayerListModel : public QAbstractListModel {
    Q_OBJECT
public:
    explicit LayerListModel(EditorSession* session, QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    bool setData(const QModelIndex& index, const QVariant& value, int role) override;
    Qt::ItemFlags flags(const QModelIndex& index) const override;

    const Layer* layerAt(int row) const;
    LayerEntry entryAt(int row) const { return entries_.value(row); }
    int rowOf(const QUuid& id) const;
    bool isFiltering() const { return !search_.trimmed().isEmpty() || !kinds_.isEmpty(); }

    void setSearchText(const QString& text);
    void setKindFilter(const QSet<LayerKind>& kinds);
    const QSet<LayerKind>& kindFilter() const { return kinds_; }
    void reload();

private:
    EditorSession* session_;
    QList<LayerEntry> entries_;
    QString search_;
    QSet<LayerKind> kinds_;
};

// Canvas-shaped thumbnails: the layer's pixels where they sit on the canvas, over a small checkerboard (or a mask,
// over its background), as CanvasThumbnail.swift draws them. Cached until the pixels, placement or theme change.
class LayerThumbnails {
public:
    static QSize fittedSize(QSize canvas, int box);
    QPixmap layer(const Layer& layer, QSize canvas, int box, qreal dpr);
    QPixmap mask(const Layer& layer, QSize canvas, int box, qreal dpr);
    void clear() { cache_.clear(); }

private:
    struct Entry {
        qint64 key = 0;
        LayerTransform transform;
        QSize canvas;
        qreal dpr = 0;
        QPixmap pixmap;
    };
    QHash<QString, Entry> cache_;
};

// Where things sit in a row, for drawing it and for clicks (NativeLayerList.swift, LayerCell).
struct LayerRowGeometry {
    QRect eye, disclosure, thumbnailSlot, thumbnail, maskSlot, mask, vectorMask, link, name, details;
    // The layer's effects, one short row each under it, with an eye and the effect's name.
    struct EffectRow {
        LayerEffectKind kind;
        QRect row, eye, label;
    };
    QList<EffectRow> effects;
    static LayerRowGeometry of(const QRect& row, const Layer& layer, int depth, QSize canvas);
};

class LayerRowDelegate : public QStyledItemDelegate {
    Q_OBJECT
public:
    LayerRowDelegate(EditorSession* session, LayerListModel* model, QObject* parent = nullptr);
    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override;
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override;
    QWidget* createEditor(QWidget* parent, const QStyleOptionViewItem& option, const QModelIndex& index) const override;
    void updateEditorGeometry(QWidget* editor, const QStyleOptionViewItem& option, const QModelIndex& index) const override;
    void clearThumbnails() { thumbnails_.clear(); }

private:
    EditorSession* session_;
    LayerListModel* model_;
    mutable LayerThumbnails thumbnails_;
};

// The list itself: click a row to make its layer active, press an eye and drag across others to show or hide them
// all, click a folder's chevron to open or close it, double-click a name to rename, drag a row to move the layer
// (onto a folder to put it inside). The active layer is the session's, not a selection of the view's.
class LayerListView : public QListView {
    Q_OBJECT
public:
    LayerListView(EditorSession* session, LayerListModel* model, QWidget* parent = nullptr);
    void renameActiveLayer();
    void scrollToActive();

signals:
    // A double-click on an adjustment layer's thumbnail opens its settings.
    void editAdjustmentRequested(const QUuid& id);
    void editTextRequested(const QUuid& id);
    // A double-click on a smart object's thumbnail (or Edit Contents): its contents open in a tab of their own.
    void editSmartObjectRequested(const QUuid& id);
    // A row dragged out of the list and let go there (global coordinates): onto another project's tab, it's copied.
    void layersDroppedOutside(const QList<QUuid>& ids, const QPoint& globalPoint);
    void exportLayersRequested(); // Export Layer(s) as PNG… in the context menu.

protected:
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;

private:
    struct DropTarget {
        bool valid = false;
        QUuid parent;
        QUuid above;
        bool atBottom = false;
        int lineY = -1;      // A line between rows, or
        int folderRow = -1;  // a folder to drop into.
        int lineDepth = 0;
    };
    DropTarget dropTarget(const QPoint& position) const;
    void finishDrag(bool drop);
    // The effect row under a point, if any.
    std::optional<std::pair<QUuid, LayerEffectKind>> effectAt(const QPoint& point, bool* onEye = nullptr) const;

    EditorSession* session_;
    LayerListModel* model_;
    QPoint pressPosition_;
    QUuid pressedLayer_;
    bool swiping_ = false;
    bool swipeVisible_ = false;
    bool dragging_ = false;
    bool dropCopies_ = false; // Alt was held as the drag was let go: Alt-drag duplicates.
    DropTarget drop_;
    // Alt-dragging an effect onto another layer copies it there.
    std::optional<std::pair<QUuid, LayerEffectKind>> effectDrag_;
    // Alt-press on a mask thumbnail: a click shows the mask alone, a drag onto another layer copies it.
    QUuid maskDrag_;
    QPoint maskDragStart_;
};

} // namespace pe
