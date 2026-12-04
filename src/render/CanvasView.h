#pragma once

#include "document/CropMath.h"
#include "document/Distort.h"
#include "document/Retouch.h"
#include "document/Document.h"
#include "document/TransformMath.h"
#include "document/Viewport.h"
#include "ui/Tools.h"

#include <QImage>
#include <QPointer>
#include <QUuid>
#include <QCursor>
#include <QTimer>
#include <QTransform>
#include <QWidget>
#include <optional>

namespace pe {

class EditorSession;

// The canvas: the document on its checkerboard in the middle of the window, zoomed and panned
// (EditorCanvas.swift). Navigation follows the original: Hand and Space drag to pan, Zoom clicks in and Alt-clicks
// out; Ctrl+wheel zooms and the wheel scrolls, as Windows apps do. The Blender preset (document/Navigation.h) changes
// the wheel, the middle button and a few keys to Blender's.
class CanvasView : public QWidget {
    Q_OBJECT
public:
    explicit CanvasView(QWidget* parent = nullptr);

    void setSession(EditorSession* session);
    void setTool(Tool tool);
    Tool tool() const { return tool_; }
    const QList<QPointF>& pencilPoints() const { return pencilPoints_; }
    const std::optional<std::pair<QPointF, QPointF>>& knifeLine() const { return knifeLine_; }
    // The Artboard tool's new frame being dragged, in document pixels.
    std::optional<QRectF> artboardDraft() const;
    // The artboard and which of its edges are under a view point (no edges: inside it).
    std::pair<QUuid, Qt::Edges> artboardHit(QPointF viewPoint) const;
    const Viewport& viewport() const { return viewport_; }

    void fit(bool enlarging);
    void centerOn(QPointF documentPoint); // Scrolls there at the same zoom.
    // Toggle Fullscreen (Ctrl+F): the canvas alone on black.
    void setCanvasOnly(bool on);
    bool isCanvasOnly() const { return canvasOnly_; }
    QColor surroundColor() const;
    class NavigatorMinimap* navigator() const { return navigator_; }
    // View > Pixel Grid: lines between document pixels from 800%.
    bool showsPixelGrid() const { return showsPixelGrid_; }
    void setShowsPixelGrid(bool on);
    // View › Outline: path layers drawn as thin lines over the rest.
    bool outlineView() const { return outlineView_; }
    void setOutlineView(bool on);
    void zoomToActualPixels();
    void zoomByStep(int step);
    // Zoom `value` (1 is 100%) about the middle of the view.
    void zoomTo(double value);
    // View › Zoom to Selection: frames the selection, else the active layer, else the whole canvas.
    void frameSelected();
    QString rendererDescription() const;

    // Document pixels ↔ this widget's coordinates.
    QPointF documentPoint(QPointF viewPoint) const;
    QPointF viewPoint(QPointF documentPoint) const;

    // What the overlay draws for the Move tool: the box's eight handles in view coordinates (empty when there is
    // no box), snap lines, and the size or angle label beside the pointer while dragging.
    QList<QPointF> transformHandles() const;
    QString dragLabel() const { return dragLabel_; }
    // The Brush's circle under the pointer, in view coordinates, and while hardness is being dragged (Shift with the
    // right button) the share of it painted at full strength.
    std::optional<QRectF> brushCircle() const;
    std::optional<double> brushHardnessShown() const;
    // Clone Stamp's source under the brush, in view coordinates, once one is set.
    std::optional<QPointF> cloneSourceMark() const;
    QPointF dragLabelPoint() const { return dragLabelPoint_; }
    // Document pixels to view coordinates, for outlines.
    QTransform documentToView() const;
    // The marching ants' dash offset, stepped by a timer while a selection shows.
    int antsPhase() const { return antsPhase_; }
    // The Crop tool's frame in view coordinates, and where its handles and edges can be grabbed: corners first, then
    // the whole top and bottom edges, then the sides (EditorCanvas.swift, TransformOverlay.swift).
    std::optional<QRectF> cropViewRect() const;
    // Guides: the one under a view point, if any; how far guides snap, in document pixels; whether a view point is on
    // the rulers along the top and left, where letting go of a guide deletes it.
    std::optional<Guide> hitGuide(QPointF viewPoint) const;
    double guideSnapTolerance() const;
    bool isOverRuler(QPointF viewPoint) const;
    QList<QPointF> cropHandles() const;
    // The Eyedropper's Sample Ring while sampling: where (view coordinates), the color sampled and the one before.
    struct SampleRing {
        QPointF at;
        QColor sampled, original;
    };
    std::optional<SampleRing> sampleRing() const;
    QList<std::pair<int, QRectF>> cropResizeRegions() const;

signals:
    void viewportChanged();
    void penSeen(); // A tablet pen touched or hovered the canvas.

protected:
    void paintEvent(QPaintEvent* event) override;
    bool event(QEvent* event) override; // Picks up a new display scale when the window moves between screens.
    void resizeEvent(QResizeEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    bool focusNextPrevChild(bool next) override; // Tab switches the Magic tool's mode instead of moving focus.
    void keyReleaseEvent(QKeyEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void tabletEvent(QTabletEvent* event) override;

private:
    void documentChanged();
    void updateViewportSize();
    // Repaints, on the GPU surface when there is one.
    void refreshView();
    void dropGpuSurface();
    QSizeF documentSize() const;
    void updateCursor();
    void paintCheckerboard(QPainter& painter, const QRectF& rect) const;
    void paintShadow(QPainter& painter, const QRectF& rect) const;
    // Move tool.
    struct Hit {
        TransformMath::Drag::Mode mode;
        int handle = 0;
    };
    std::optional<Hit> hitTransform(QPointF point) const;
    std::optional<QUuid> pressLayer(QPointF pixel, Qt::KeyboardModifiers modifiers, bool& picked) const;
    void beginTransformDrag(QPointF point, Qt::KeyboardModifiers modifiers);
    void dragTransform(QPointF point, Qt::KeyboardModifiers modifiers);
    void finishTransformDrag(bool commit);
    void updateHoverDistances(Qt::KeyboardModifiers modifiers);
    QCursor transformCursor(QPointF point) const;
    // Brush.
    void brushPainted(const QRectF& documentRect);
    void beginBrush(QPointF point, Qt::KeyboardModifiers modifiers, double pressure);
    void continueBrush(QPointF point, double pressure);
    void finishBrush();
    void beginTipDrag(QPointF point, Qt::KeyboardModifiers modifiers);
    void dragTip(QPointF point, Qt::KeyboardModifiers modifiers);
    QCursor resizeCursor(int handle) const;
    // Marquee and Lasso.
    bool isBrushTool() const { return tool_ == Tool::Brush || tool_ == Tool::SpotHealing || tool_ == Tool::CloneStamp || tool_ == Tool::Blur; }
    PaintTool paintTool() const {
        return tool_ == Tool::SpotHealing ? PaintTool::SpotHealing : tool_ == Tool::CloneStamp ? PaintTool::CloneStamp
               : tool_ == Tool::Blur      ? PaintTool::Blur
                                          : PaintTool::Brush;
    }
    bool isSelectionTool() const { return tool_ == Tool::Marquee || tool_ == Tool::Lasso || tool_ == Tool::Wand; }
    void selectionMouseDown(QPointF point, Qt::KeyboardModifiers modifiers, int clickCount);
    void dragMarqueeDraft(QPointF pixel, Qt::KeyboardModifiers modifiers);
    void dragSelection(QPointF point, Qt::KeyboardModifiers modifiers);
    void finishSelectionDrag();
    void updateAntsTimer();
    bool handleSelectionKey(int key, Qt::KeyboardModifiers modifiers);
    // Crop.
    void beginCropDrag(QPointF point);
    void dragCrop(QPointF point, Qt::KeyboardModifiers modifiers);
    bool handleCropKey(int key);
    std::optional<CropMath::Drag> cropDrag_;
    bool guideDragging_ = false;
    bool canvasOnly_ = false;
    bool showsPixelGrid_ = true;
    bool outlineView_ = false;
    class NavigatorMinimap* navigator_ = nullptr;
    std::optional<CropMath::Snap> cropSnap_;
    static QCursor rotationCursor(double angle);

    QPointer<EditorSession> session_;
    QPointer<QWidget> gpu_; // GpuCanvasSurface when the GPU canvas is in use.
    Viewport viewport_;
    QImage flattened_;
    // The picture as View › CMYK shows it (through proofLookup_), or null for the document's own colors.
    QImage proofed_;
    QByteArray proofLookup_;
    void refreshProof(bool force);
    const QImage& shownImage() const { return proofed_.isNull() ? flattened_ : proofed_; }
    // Zoomed in: the visible part drawn again at the screen's resolution, paths and text sharp (SharpRender.h); the
    // overlay draws it over the document's own pixels once it's ready.
    QImage sharp_;
    QRectF sharpRegion_;
    QTimer sharpTimer_;
    void renderSharpView();
public:
    const QImage& sharpImage() const { return sharp_; }
    QRectF sharpRegion() const { return sharpRegion_; }
private:
    QSize lastDocumentSize_;
    QUuid lastDocumentID_;
    Tool tool_ = Tool::Move;
    bool spaceHeld_ = false;
    bool panning_ = false;
    // Ctrl+middle-drag with the Blender preset: zooms about where it started.
    struct ZoomDrag {
        QPointF anchor;
        double zoom = 1;
    };
    std::optional<ZoomDrag> zoomDrag_;
    QPointF lastPointer_;
    QWidget* overlay_ = nullptr;
    std::optional<TransformMath::Drag> drag_;
    // A distortion's drag: one corner, an edge's two, or all four (inside the shape).
    struct DistortDrag {
        QPointF start;
        DistortWarp::Corners original;
        int handle = -1; // Handle order; -1 moves the whole shape.
    };
    std::optional<DistortDrag> distortDrag_;
    bool duplicateOnDrag_ = false;
    QString dragLabel_;
    QPointF dragLabelPoint_;
    QPointF hoverPoint_;
    bool painting_ = false;
    bool sampling_ = false; // Dragging on the canvas with the Color Picker open, or the Eyedropper.
    bool palettePicking(Qt::KeyboardModifiers modifiers) const;
    static QCursor eyedropperCursor();
    std::optional<QPointF> sampleRingAt_;
    QColor samplingOriginal_;
    std::optional<QColor> shownColor(QPointF point) const; // What the canvas shows there, opaque.
    std::optional<QPointF> hueTargetStart_;
    std::optional<bool> progressiveDrag_; // Dragging Progressive Blur's line: true for its end, false for its start.
    bool cameraRawToolArmed() const;
    bool cameraRawDrag_ = false;
    std::optional<bool> gradientDrag_;
    bool shapeDragging_ = false;
    QList<QPointF> pencilPoints_; // The Pencil's line so far, in document pixels.
    QList<double> pencilPressures_; // With a pen, its pressure at each of them.
    std::optional<std::pair<QPointF, QPointF>> knifeLine_; // The Knife's cut so far.
    std::optional<std::pair<QPointF, QPointF>> artboardDraft_;
    bool penDragging_ = false;  // Pulling out the handles of the Pen's new point.
    bool nodeDragging_ = false; // Dragging points, a handle or the whole path with the Node tool.
    // The Type tool: a press, and the box a drag from it draws; the editor while text is typed.
    std::optional<QPointF> typePress_;
    QPointF typePointer_;
    QPointer<class CanvasTextEditor> textEditor_;
    void syncTextEditor();
    // Dragging the text box's edges or corners (handle order, as the Move tool's): the box at the press.
    struct TextResize {
        int handle;
        QRectF start;
        QPointF pressed;
    };
    std::optional<TextResize> textResize_;
    std::optional<int> textBoxHandleAt(QPointF viewPoint) const;
public:
    // The text box's eight handles while text is typed, in view coordinates.
    QList<QPointF> textBoxHandles() const;
    // The box being dragged out for paragraph text, in view coordinates.
    std::optional<QRectF> typeBox() const;
    class CanvasTextEditor* textEditor() const;
private:     // Dragging the pending gradient's line: true for its end, false for its start.
    void beginGradientDrag(QPointF point);          // A Camera Raw eyedropper, targeted drag or guide under way.
    bool rgbSplitDrag_ = false;           // Dragging RGB Split's Radial center, or Volumetric Light's light.
    void sampleColor(QPointF point);
    bool penSeen_ = false;
    struct TipDrag {
        QPointF start;
        double diameter;
        double hardness;
        bool hardnessShown;
    };
    std::optional<TipDrag> tipDrag_;
    // Selection tools.
    std::optional<Document> flattenedFrom_; // What flattened_ shows, without its selection.
    std::optional<QPointF> selectionDragStart_; // Moving the outline: the pixel grabbed.
    std::optional<QPointF> pixelMoveStart_;     // Ctrl-dragging the selected pixels: the pixel grabbed.
    bool selectionDragging_ = false;           // Drawing an outline with the button down.
    bool marqueeConstrainArmed_ = true;        // Shift squares only once pressed after the drag began.
    std::optional<QPointF> marqueeDragPixel_;
    struct MarqueeMove {
        QPointF pixel;
        QPointF anchor;
        QSizeF size;
    };
    std::optional<MarqueeMove> marqueeMoveStart_; // Space held mid-drag: the box follows the pointer.
    QTimer antsTimer_;
    // A Marquee drawn or a selection dragged past the view's edge scrolls the document along (EditorCanvas.swift).
    QTimer autoscroll_;
    QPointF autoscrollPoint_;
    Qt::KeyboardModifiers autoscrollModifiers_;
    QPointF autoscrollDelta(QPointF viewPoint) const;
    void updateAutoscroll(QPointF viewPoint, Qt::KeyboardModifiers modifiers);
    void stepAutoscroll();
    int antsPhase_ = 0;
};

} // namespace pe
