#pragma once

#include "document/Adjustments.h"
#include "document/Cmyk.h"
#include "document/Movie.h"
#include "document/RawDevelop.h"
#include <QFutureWatcher>
#include "document/BrushStroke.h"
#include "document/ColorPicker.h"
#include "document/Distort.h"
#include "document/Document.h"
#include "document/Swatches.h"
#include "document/Symbols.h"
#include "document/Guides.h"
#include "document/LayerAlign.h"
#include "document/LayerDistances.h"
#include "document/LayerEffects.h"
#include "document/MagicWand.h"
#include "document/Gradient.h"
#include "document/Shape.h"
#include "document/Vector.h"
#include "document/VectorGeometry.h"
#include "document/Retouch.h"
#include "document/Text.h"
#include "document/History.h"
#include "document/TransformMath.h"

#include <QColor>
#include <QHash>
#include <QJsonObject>
#include <QFutureWatcher>
#include <QObject>
#include <QSet>
#include <array>
#include <functional>
#include <memory>
#include <optional>

namespace pe {

// The open project: its document, undo history, file and saved state (EditorSession.swift, document parts).
// Every change goes through edit(), which records undo and tells the interface.
class EditorSession : public QObject {
    Q_OBJECT
public:
    explicit EditorSession(QObject* parent = nullptr);
    ~EditorSession() override;

    const std::optional<Document>& document() const { return document_; }
    QString filePath() const { return filePath_; }
    bool isModified() const { return document_ && history_.position() != savedPosition_; }
    const History& history() const { return history_; }

    // A new canvas with one layer: a Background filled with `background`, or an empty Layer 1 when transparent.
    void newDocument(int width, int height, double resolution, std::optional<QColor> background);
    // Open a .comp project. Returns an error message, or empty on success.
    QString open(const QString& packagePath);
    // Save to `packagePath`, or to the current file when empty. Returns an error message, or empty on success.
    QString save(const QString& packagePath = {});
    // The same, written from a copy of the document on a worker thread while editing carries on. Returns an error
    // only when the save can't start; saveFinished reports how it ended. Only the version captured counts as saved.
    QString saveInBackground(const QString& packagePath = {});
    bool isSaving() const { return saveWatcher_ != nullptr; }
    void waitForSave();
    void close();
    // The project as it is on disk now, written by something else: the same layers selected and folders open where
    // they still exist. Unsaved work here is lost, so the window asks first (externalChange).
    QString reloadFromDisk();
    class ProjectWatcher* projectWatcher() const { return watcher_; }

    // Bring in an image file as a new layer on top, centered (or centered on `center`, in document pixels).
    // With no document open, the image starts one at its own size. Returns an error message, or empty.
    // A camera RAW comes in developed with `raw` (the Develop dialog's choices), or as shot.
    QString importImage(const QString& path, std::optional<QPointF> center = std::nullopt, const RawDevelop::Settings* raw = nullptr);
    // A Photoshop file read into a document (PsdImport): it becomes the document when there is none, otherwise its
    // layers come in as a folder named `name`, centered (or centered on `center`).
    void importDocument(const Document& source, const QString& name, std::optional<QPointF> center = std::nullopt, const QString& label = {});
    // Movie layers (MovieActions.cpp, MovieFramePicker.swift): a frame of a movie as a layer, linked to its file so the
    // timeline under the canvas can scrub, play and pick another frame.
    const Layer* movieLayer() const; // The active layer when it's one.
    void insertMovie(const QImage& frame, const MovieLink& link, const QString& name, std::optional<QPointF> center = std::nullopt);
    void selectMovieFrame(const QUuid& id, const QImage& frame, double seconds); // "Select Movie Frame".
    void grabMovieFrame(const QUuid& id); // Its frame as a still layer above it.
    void relinkMovie(const QUuid& id, const MovieLink& link, const QImage& frame);
    // While a movie plays or is scrubbed: the frame shows on the canvas without being an edit.
    void setMoviePreview(const QUuid& id, const QImage& frame);
    void clearMoviePreview();
    // Animated GIF layers (GifActions.cpp): the active layer when it is one, the frame it shows, and its frames' edits.
    const Layer* gifLayer() const;
    bool selectGifFrame(int index);
    void duplicateGifFrame(int index);
    void deleteGifFrame(int index);
    void setGifTiming(bool uniform, double seconds);
    // Whether the last import was a camera RAW, whose develop step (Camera Raw) follows.
    bool lastImportWasRaw() const { return lastImportWasRaw_; }
    // The profile the last imported CMYK JPEG or TIFF came in through, which proofing then goes back to.
    const std::optional<CmykProfile>& lastImportCmykProfile() const { return lastImportCmyk_; }
    // The flattened document as PNG, with the document's resolution. Doesn't change the saved state.
    QString exportPng(const QString& path) const;

    // Apply `change` to the document as one undoable step named `label`. Returns false (and records nothing)
    // when there is no document or the change leaves it as it was.
    bool edit(const QString& label, const std::function<void(Document&)>& change);
    // A step made of many changes (a slider drag, an eye swipe): everything between beginEdit and the matching
    // endEdit is one undo step, recorded only if the document ended up different. Steps nest.
    void beginEdit(const QString& label);
    void endEdit();
    void undo();
    static void keepHdrLight(const Document& before, Document& after);
    void redo();
    void setActiveLayer(const QUuid& id); // Not an undo step, as in the original.

    // The document as the canvas shows it: with a blend mode being previewed from the blend menu.
    Document displayDocument() const;

    // Layers panel actions (EditorSession.swift, LayerGroups.swift, LayerAppearance.swift). Each is one undo step
    // named as in the original and does nothing when it can't apply.
    const Layer* activeLayer() const;
    // The layers chosen in the panel (Ctrl- and Shift-click): always the active one too, bottom-to-top order
    // doesn't matter. Not part of undo, as in the original.
    QSet<QUuid> selectedLayerIDs() const;
    void selectLayers(const QSet<QUuid>& ids, const QUuid& primary);
    void toggleLayerSelection(const QUuid& id);
    bool canEditLayers() const { return document_.has_value(); }
    bool canEditAppearance() const; // Blend mode: a single layer, not a folder.
    bool canEditOpacity() const;    // Opacity: any layer, folders too.
    QString nextLayerName() const;
    void addBlankLayer();
    void addGroup();
    // The selected layers (folders with their contents) into a new folder where the topmost of them was.
    void groupSelectedLayers();
    bool canUngroupLayers() const { const Layer* layer = activeLayer(); return layer && layer->isGroup; }
    void ungroupLayers();
    void moveActiveLayerOutOfGroup();
    bool canMoveActiveLayer(int offset) const;
    void moveActiveLayer(int offset); // Up (+1) or down (-1) among its siblings.
    void deleteSelectedLayers();
    // Hide Layer / Show Layer from the menu: the selected layers all hidden, or with the active one hidden, all shown.
    void toggleSelectedLayersVisibility();
    void deleteLayer(const QUuid& id);
    void deleteActiveLayer();
    void renameLayer(const QUuid& id, const QString& name);
    void toggleLayerVisibility(const QUuid& id);
    // The base and the layers clipped to it, when `id` is a clipped layer whose base is hidden.
    QList<QUuid> hiddenClippingStack(const QUuid& id) const;
    // Press on an eye: shows or hides the layer and returns the state it got; dragging on gives every eye passed
    // over that state; all of it one undo step.
    std::optional<bool> beginVisibilitySwipe(const QUuid& id);
    void setVisibilityInSwipe(const QUuid& id, bool visible);
    void endVisibilitySwipe() { endEdit(); }
    void beginOpacityEdit();
    void finishOpacityEdit();
    void setLayerOpacity(double opacity);
    void setLayerBlendMode(BlendMode mode);
    void previewBlendMode(std::optional<BlendMode> mode);
    // Move a layer (a folder with its contents) into `parent` (null: the root), just above `above`, or at the
    // bottom, or else on top.
    bool canPlaceLayer(const QUuid& id, const QUuid& parent) const;
    bool placeLayer(const QUuid& id, const QUuid& parent, const QUuid& above = {}, bool atBottom = false);
    // Alt-drag in the Layers panel: a copy of the layer (a folder with its contents) placed there; "Duplicate Layer".
    bool duplicateLayerTo(const QUuid& id, const QUuid& parent, const QUuid& above = {}, bool atBottom = false);
    const QSet<QUuid>& collapsedGroups() const { return collapsed_; }
    void toggleGroupExpansion(const QUuid& id);

    // MARK: Move tool (EditorSession.swift transform parts, Crop.swift snapping, SelectionClipboard.swift duplicate)
    struct TransformEdit {
        QUuid layerID;
        LayerTransform draft;
        // Several layers, or a folder's contents: the draft is the upright box around them all when the edit
        // began, and each member follows it from where it was.
        bool group = false;
        LayerTransform box;
        QHash<QUuid, LayerTransform> originals;
        bool fromFields = false; // Typed in the bar: applied when the field is done with it.
        // Free distortion: the shape's corners. It resamples the pixels, so it waits for Apply (persistent).
        std::optional<DistortWarp::Corners> corners;
        bool persistent = false;
        // An unlinked mask selected: the edit places the mask alone (its placement), not the layer.
        bool mask = false;
        // Ctrl+T with a selection (FloatingSelection.swift): the selected pixels lifted onto a temporary layer (the
        // edited one), merged back into their layer on Apply; Escape restores the document as it was.
        struct Floating {
            QUuid sourceID;
            std::shared_ptr<const Document> before;
            QSet<QUuid> beforeSelected;
            LayerTransform original;
            QSize pixelSize;
        };
        std::optional<Floating> floating;
    };
    // Ctrl+T: the selected pixels when there's a selection on a pixel layer ("Transform Selection"), else the layer.
    bool canTransformSelection() const;
    void transformCommand();
    bool beginSelectionTransform();
    // The Move tool places the active layer's mask on its own: it's selected in the Layers panel and unlinked.
    bool transformTargetsMask() const;
    // Several selected layers, or a folder, transform together.
    bool transformsAsGroup() const;
    // The visible pixel layers a group transform moves: selected ones and those inside selected folders.
    QList<QUuid> groupTransformMembers() const;
    std::optional<LayerTransform> groupTransformBox() const;
    bool canTransform() const;
    const std::optional<TransformEdit>& transformEdit() const { return transform_; }
    // Where the Move tool's box sits: the pending draft, else the group's box, else the active layer.
    std::optional<LayerTransform> editedTransform() const;
    QSet<QUuid> movingLayerIDs() const;
    void beginTransform();
    void previewTransform(const LayerTransform& draft); // Shown on the canvas, not yet a step.
    void commitTransform();                             // "Transform Layer(s)", one undo step.
    void cancelTransform();
    void nudgeLayer(double dx, double dy);              // Arrow keys.
    // Alt-drag: copies of the selected layers, which the drag then moves; one undo step with the move.
    void beginDuplicateTransform();
    void duplicateAndNudgeLayer(double dx, double dy);  // Alt-arrow.
    void duplicateLayers(const QList<QUuid>& ids, const QString& label = QStringLiteral("Duplicate Layer"));
    // Snapping to the canvas and other layers, within `tolerance` document pixels; the lines it lands on are kept
    // for the canvas to draw.
    LayerTransform snappedMove(const LayerTransform& draft, double tolerance);
    QPointF snappedResizePoint(QPointF point, const TransformMath::Drag& drag, bool proportional, double tolerance,
                               const std::function<LayerTransform(QPointF)>& update);
    void clearSnapGuides();
    // Typed values in the Move tool's bar show on the canvas as they change and apply as one step once the field is
    // done with them (TransformInspector.swift). 100% scale is the layer's pixels, or the group's box.
    std::optional<QSizeF> transformPixelSize() const;
    void changeTransformFromFields(const std::function<void(LayerTransform&)>& update);
    void finishTransformFields();
    // Ctrl-drag on a handle: the corners start moving freely, and the edit waits for Apply (Distort.swift).
    void beginDistort();
    void previewCorners(const DistortWarp::Corners& corners); // A shape with no area is ignored.
    // Where a distortion in progress takes a layer: its box under the edit and that box's corners.
    std::optional<std::pair<LayerTransform, DistortWarp::Corners>> distortTarget(const QUuid& layerID) const;
    // Align and Distribute (LayerAlign.swift): each selected layer on its own, a selected folder's contents as one.
    struct AlignmentItem {
        QList<QUuid> members;
        QRectF box;
    };
    QList<AlignmentItem> alignmentItems() const;
    bool canAlignLayers() const;
    bool canDistributeLayers() const; // Three or more.
    void alignLayers(LayerAlignment alignment);
    void distributeLayers(LayerDistribution distribution);
    // View › Show › Distances (LayerDistances.swift): the gaps around a layer being dragged, or with Ctrl held, from the
    // selected layers to the one under the pointer or the canvas.
    // View › Show Extras (Ctrl+H outside the Move tool): the selection's edges and the guides together, to see the
    // picture alone. On only while both show, so Ctrl+H hides whatever shows and, again, brings it all back. The
    // edges come back by themselves with the next selection; guides turned off with Ctrl+; stay off.
    bool showsSelectionEdges() const;
    bool showsExtras() const { return showsSelectionEdges() && !extrasHideGuides_; }
    void setShowsExtras(bool on);
    bool guidesShown() const { return showsGuides_ && !extrasHideGuides_; }
    const QList<DistanceLine>& distanceLines() const { return distanceLines_; }
    void showMovingDistances(const LayerTransform& draft);
    void showHoverDistances(QPointF pixel);
    void setDistanceLines(const QList<DistanceLine>& lines);
    const QList<double>& snapGuidesX() const { return snapX_; }
    const QList<double>& snapGuidesY() const { return snapY_; }
    bool snappingEnabled = true;
    bool locksTransformRatio = true;
    bool transformAutoSelect = false; // Ctrl held at the press does the opposite.
    // 1–9 set the selected layers' opacity in tens, 0 to 100%; two quick digits set it exactly (45 → 45%).
    // `target`: what the keys set with the tool in hand: the selected layers, the brush tools' opacity, or the
    // gradient's.
    enum class OpacityKeys { Layers, Brush, Gradient };
    void typeOpacityDigit(int digit, qint64 timeMs, OpacityKeys target = OpacityKeys::Layers);
    void setSelectedLayersOpacity(double opacity);

    // MARK: Brush and Eraser (EditorSession+Brush.swift)
    const BrushSettings& brushSettings() const { return brushSettings_; }
    void setBrushSettings(BrushSettings settings); // Kept in range; brushSettingsChanged.
    bool brushErasing() const { return brushErasing_; } // The Brush's Erase mode (E); Paint is B.
    void setBrushErasing(bool erasing);
    // [ and ]: a fifth bigger or smaller, at least a pixel. { and }: hardness to the next quarter.
    void changeBrushSize(bool increase);
    void changeBrushHardness(bool increase);
    bool canPaint() const;
    // Why a stroke can't start on the active layer, for the alert; empty when nothing about it is in the way.
    QString paintRefusal() const;
    // `zoom` is the canvas's, so Smoothing's string has the same length on screen at any zoom. False when refused
    // (paintRefused carries why).
    // `tool`: Spot Healing, Clone Stamp and Blur paint through the same stroke (Smudge and Liquify warp instead).
    bool beginBrushStroke(QPointF point, double pressure = 1, double zoom = 1, PaintTool tool = PaintTool::Brush);
    void continueBrushStroke(QPointF point, double pressure = 1, double zoom = 1);
    void endBrushStroke();   // "Brush Stroke", "Erase", "Spot Healing", "Clone Stamp", "Blur", ...: one undo step.
    void cancelBrushStroke();
    const BrushStroke* brushStroke() const { return gradient_ ? nullptr : brush_.get(); }
    const WarpStroke* warpStroke() const { return warp_.get(); }
    bool isPainting() const { return (brush_ && !gradient_) || warp_; }

    // MARK: Spot Healing, Clone Stamp and the Blur tool (BrushControls.swift, CloneStamp.swift, BlurTool.swift)
    SpotHealingMode spotHealingMode() const { return spotHealingMode_; }
    void setSpotHealingMode(SpotHealingMode mode);
    // Which layers Spot Healing rebuilds from; the healed pixels go into the active layer.
    SampleLayers spotHealingSample() const { return spotHealingSample_; }
    void setSpotHealingSample(SampleLayers sample);
    // Which layers Blur softens and Smudge drags; Liquify always moves the active layer's own pixels.
    SampleLayers blurSample() const { return blurSample_; }
    void setBlurSample(SampleLayers sample);
    BlurToolMode blurMode() const { return blurMode_; }
    void setBlurMode(BlurToolMode mode);
    void setBlurRadius(double radius); // 0.5–50.
    const CloneSettings& cloneSettings() const { return cloneSettings_; }
    void setCloneSettings(const CloneSettings& settings);
    // Alt-click: where Clone Stamp copies from. A new source starts a new alignment.
    std::optional<QPointF> cloneSource() const { return cloneSource_; }
    void setCloneSource(QPointF point);
    // The whole-pixel offset a stroke starting at `point` would copy with; none without a source.
    std::optional<QPointF> cloneStrokeOffset(QPointF point) const;
    // Where the source sits for a brush at `point`, for the canvas's crosshair.
    std::optional<QPointF> cloneSamplePoint(QPointF point) const;
    // Tab: the tool's next mode (Spot Healing's type, Blur's mode, Clone Stamp's sample).
    void cycleRetouchMode(PaintTool tool);

    // MARK: Gradient (Gradient.swift): a line dragged on the canvas fills the layer or mask, pending (its ends still
    // draggable) until Apply, Enter, or switching tools, layers or targets; Escape or Cancel drops it.
    const GradientSettings& gradientSettings() const { return gradientSettings_; }
    void setGradientSettings(const GradientSettings& settings); // gradientChanged; re-fills a pending gradient.
    const std::optional<GradientLine>& gradientEdit() const { return gradient_; }
    // Starts a new line at `point`; on the pending gradient's own target it replaces that one's line. False when refused.
    bool beginGradient(QPointF point);
    void moveGradient(std::optional<QPointF> start, std::optional<QPointF> end);
    void endGradientDrag(); // A click without a line leaves nothing pending.
    void cancelGradient();
    void commitGradient(); // "Gradient" or "Gradient Mask", one undo step.
    void resolveGradient() { if (gradient_) commitGradient(); }
    // The colors it runs between, for the target (black and white on a mask) and the swatch.
    std::pair<QColor, QColor> gradientColors() const;

    // MARK: Shape (ShapeTool.swift): rectangles, ellipses and lines dragged out on new layers that stay editable: the
    // Shape bar recolors, strokes and rounds the selected one, and scaling it draws it again at the new size.
    struct ShapeToolSettings {
        double cornerRadius = 0;
        bool smoothing = false;
        double lineWidth = 4;
        ShapeLineStyle lineStyle = ShapeLineStyle::Solid;
        ShapeLineCap lineCap = ShapeLineCap::Square;
        double strokeWidth = 0;
        QColor strokeColor = Qt::black;
    };
    // A shape being dragged out, in whole document pixels, drawn with `style` (fixed when the drag starts).
    struct ShapeDraft {
        QPointF anchor;
        QRectF rect;
        std::optional<QPointF> end; // A line's other end.
        ShapeStyle style;
    };
    ShapeKind shapeKind() const { return shapeKind_; }
    void setShapeKind(ShapeKind kind); // shapeChanged
    void toggleShapeKind();            // Shift-U and Tab: Rectangle, Ellipse, Line.
    // The Shape tool opens on the kind of the selected shape, so a line isn't edited as a rectangle.
    void adoptShapeKindFromSelection();
    const ShapeToolSettings& shapeSettings() const { return shapeSettings_; }
    const std::optional<ShapeDraft>& shapeDraft() const { return shapeDraft_; }
    void beginShape(QPointF point);
    // Shift makes a square or circle (or snaps a line to 45°); Alt grows the shape from its center.
    void dragShape(QPointF point, bool square, bool fromCenter);
    // The dragged line's ends, nudged onto the pixel grid for its width.
    std::optional<std::pair<QPointF, QPointF>> shapeLineEnds() const;
    void finishShape(); // A new layer above the active one ("Rectangle"…); a click without a drag makes nothing.
    void cancelShape();
    // The rectangle or ellipse, or the line, the bar edits: the only selected layer, still the shape it was drawn as.
    const Layer* editingShapeLayer() const;
    const Layer* editingLineLayer() const;
    // What the bar shows and sets: the selected shape's values, otherwise the next shape's.
    QColor displayedShapeFill() const;
    QColor displayedShapeStroke() const;
    double displayedStrokeWidth() const;
    double displayedCornerRadius() const;
    bool displayedShapeSmoothing() const;
    double displayedLineWidth() const;
    ShapeLineStyle displayedLineStyle() const;
    ShapeLineCap displayedLineCap() const;
    void setDisplayedStrokeWidth(double width);
    void setDisplayedCornerRadius(double radius);
    void setDisplayedShapeSmoothing(bool on);
    void setDisplayedLineWidth(double width);
    void setDisplayedLineStyle(ShapeLineStyle style);
    void setDisplayedLineCap(ShapeLineCap cap);
    // A slider or scrub drag is one "Shape Style" step.
    void beginShapeStyleEdit();
    void finishShapeStyleEdit();
    // The Color Picker on the fill (the selected shape's, or the next shape's) or the stroke.
    void openShapeFillPicker();
    void openShapeStrokePicker();
    // MARK: Pen and Node (vector paths, Vector.h). The Pen draws a path a point at a time on a new vector layer (or
    // adds to the selected one); the Node tool moves the points and handles of the selected vector layer.
    struct PenDraft {
        VectorPath path;   // Document pixels; the contour being drawn is the last.
        QUuid layerID;     // Adding a contour to this vector layer; null for a new layer.
        bool dragging = false;
        QPointF hover;     // Where the next segment would go, for the preview.
    };
    const std::optional<PenDraft>& penDraft() const { return penDraft_; }
    const VectorStyle& penStyle() const { return penStyle_; }
    void setPenStyle(const VectorStyle& style); // vectorChanged
    // A press: a new point, or a click on the first point closes the contour (and finishes it).
    void penPress(QPointF point, double closeTolerance);
    // Dragging out of a press pulls the new point's handles, mirrored; `breakHandle` (Alt) moves only the outgoing one.
    void penDrag(QPointF point, bool breakHandle);
    void penRelease();
    void penHover(QPointF point);
    void finishPen(); // Enter, or another tool: the path becomes a layer ("Path 1") or joins the one it was added to.
    void cancelPen(); // Escape: the path being drawn is dropped.

    // Which part of a path: an anchor, or one of its handles.
    struct NodeRef {
        enum class Part { Anchor, In, Out };
        int contour = -1, node = -1;
        Part part = Part::Anchor;
        friend bool operator==(const NodeRef&, const NodeRef&) = default;
    };
    // The vector layer the Node tool edits: the active layer, when it is one.
    const Layer* nodeLayer() const;
    // That layer's path in document pixels, with a drag under way.
    VectorPath nodePath() const;
    const QList<NodeRef>& selectedNodes() const { return selectedNodes_; }
    void setSelectedNodes(const QList<NodeRef>& nodes); // vectorChanged
    // The anchor or handle at `point` (handles only of selected anchors), within `tolerance` document pixels.
    std::optional<NodeRef> nodeAt(QPointF point, double tolerance) const;
    // A press on an anchor or handle: selects it (Shift adds) and starts dragging; a press elsewhere on the layer's
    // path drags it whole; anywhere else clears the selection. Returns whether something is being dragged.
    bool beginNodeDrag(QPointF point, double tolerance, bool add);
    // `snapTolerance`: the dragged point snaps to other points, guides, the grid, the canvas and layers (View › Snap).
    void dragNodes(QPointF point, bool breakHandles, double snapTolerance = 0);
    // A point the Pen or Node tool is placing, snapped: onto another path's point (or a point of the path not in
    // `excluding`) within `tolerance`, else each axis onto the lines moves snap to. The snap shows on the canvas.
    QPointF snappedVectorPoint(QPointF point, double tolerance, const QList<NodeRef>& excluding = {});
    const std::optional<QPointF>& vectorSnap() const { return vectorSnap_; }
    void clearVectorSnap();
    void endNodeDrag(); // "Edit Path", one undo step.
    // A point on a segment near `point`, splitting it where it is without changing its shape. "Add Point".
    bool insertNodeAt(QPointF point, double tolerance);
    void deleteSelectedNodes();                  // "Delete Points"; a contour left with fewer than 2 goes.
    void setSelectedNodeKind(NodeKind kind);     // "Corner" drops the handles; "Smooth" and "Symmetric" pull them out.
    void toggleNodeKindAt(const NodeRef& node);  // Alt-click: a corner becomes smooth, a curve a corner.
    // The fill and stroke the Pen and Node bars show: the selected path layer's, which they restyle ("Path Style"),
    // else the Pen's for the next path.
    const Layer* vectorStyleLayer() const;
    VectorStyle displayedVectorStyle() const;
    void setDisplayedVectorStyle(const VectorStyle& style);
    // A slider or scrub drag is one "Path Style" step.
    void beginVectorStyleEdit();
    void finishVectorStyleEdit();
    // The Color Picker on the fill or the stroke; OK sets it (a fill or stroke that was off is turned on). `index`
    // picks one of several fills or strokes (-1: the top one); `stop`, a gradient's color (-1: a solid color).
    void openVectorColorPicker(bool fill, int index = -1, int stop = -1);
    bool pickerPreviewsVector() const { return pickerVector_.has_value(); }

    // Vector masks (Layer › Vector Mask): the active path clips the layer under it, sharp and editable with the Node
    // tool; released, it becomes a path layer again; rasterized, a pixel mask to paint on.
    bool canUsePathAsMask() const;
    void usePathAsVectorMask(); // "Vector Mask"
    bool hasVectorMask() const; // The active layer has one.
    void releaseVectorMask();   // "Release Vector Mask"
    void rasterizeVectorMask(); // "Rasterize Vector Mask"
    void deleteVectorMask();    // "Delete Vector Mask"
    void setVectorMaskEnabled(bool on); // "Disable Vector Mask" / "Enable Vector Mask"
    // A path to a selection and back (Ctrl+Enter, as in Photoshop): the active path's outline (or the vector mask's)
    // combined with the selection by `mode`; and the selection's outline as a new path layer.
    bool canSelectPath() const;
    void selectPath(SelectionMode mode); // "Selection from Path"
    void pathFromSelection();           // "Path from Selection"
    // The Pencil: a freehand line through `points` (document pixels) as smooth curves on a new path layer, within
    // `tolerance` pixels; closed when it ends near where it started.
    // The Pencil's line, fitted; a pen's `pressures` (one a point) that vary make its stroke's width follow them.
    void addPencilPath(const QList<QPointF>& points, double tolerance, const QList<double>& pressures = {});
    // Layer › Path Operations: the selected path layers combined into the lowest one, which keeps its look.
    bool canCombinePaths() const;
    void combineSelectedPaths(PathOperation operation);
    // Layer › Expand Stroke: the active path's stroke becomes a filled shape (its fill, if any, stays below).
    bool canExpandStroke() const;
    void expandActiveStroke();
    // The Knife: a straight cut through the active path layer splits it into two layers. False when it misses.
    bool knifeCut(QPointF from, QPointF to);
    // Layer › Convert Text to Curves: the active text layer's letters as a path layer (a folder of them when the
    // letters have several colors), keeping its name, opacity, blend mode, mask and effects.
    bool canConvertTextToCurves() const;
    bool convertTextToCurves();
    // Layer › Text on Path: with a text layer and a path layer selected, the text's letters set along the path's first
    // line as a new path layer (a folder of them by color), the text layer hidden so it can be edited and set again.
    bool canPutTextOnPath() const;
    bool putTextOnPath();

    // MARK: Artboards (Artboard.h)
    // A new artboard over `rect` (document pixels), the canvas growing to hold it. Layers at the top level lying
    // wholly inside it move in. Without a rect: beside the last artboard, else around the selected layers, else the
    // canvas.
    bool addArtboard(std::optional<QRectF> rect = std::nullopt);
    bool canRemoveArtboard() const;
    void removeArtboard(); // The selected artboard becomes a plain folder.
    void setArtboardBackground(const QUuid& id, const std::optional<QColor>& background);
    // The Artboard tool's drag: moving one (with its content) or one of its edges; edges are Qt::Edges.
    void startArtboardDrag(const QUuid& id, QPointF from, Qt::Edges edges = {});
    void dragArtboard(QPointF to);
    void endArtboardDrag();
    bool artboardDragging() const { return artboardDrag_.has_value(); }
    // Grows or shrinks the canvas to just hold every artboard.
    bool fitCanvasToArtboards();
    // Makes a vector layer of `path` (document pixels) with `style`, above the active layer. Returns its id.
    QUuid addVectorLayer(const VectorPath& path, const VectorStyle& style, const QString& name);

    // MARK: Smart objects (SmartObject.h, SmartObjectActions.cpp): layers holding a document of their own, transformed
    // without losing detail and edited in a tab of their own.
    // The selected layers (folders with their contents) into one smart object where the topmost of them was.
    bool canConvertToSmartObject() const;
    void convertToSmartObject(); // "Convert to Smart Object"
    // The active layer, when it's a smart object (and the only one selected).
    const Layer* smartObjectLayer() const;
    // Edited contents back from their tab: every instance (each layer with contents of that id) shows them. False when
    // no layer here holds them any more.
    bool updateSmartObject(const QUuid& contentID, const Document& contents); // "Edit Smart Object"
    // The smart object as plain pixels, its picture kept ("Rasterize Layer").
    void rasterizeSmartObject();
    // A copy above it with contents of its own, so editing one leaves the other ("New Smart Object via Copy").
    // Duplicate Layer makes another instance instead, sharing the contents.
    void newSmartObjectViaCopy();
    // Other contents for the active smart object and its instances ("Replace Contents"): an image or a project.
    bool replaceSmartObjectContents(const Document& contents);
    // A picture or project brought in as a smart object, centered (or on `center`), above the active layer ("Place
    // Embedded"). Starts a document at its size when none is open.
    void placeEmbedded(const Document& contents, const QString& name, std::optional<QPointF> center = std::nullopt);
    // An image file read for Place Embedded or Replace Contents: a .comp project as it is, anything else as one layer.
    // None, with `error` saying why, when it can't be read.
    static std::optional<Document> readEmbeddable(const QString& path, QString& error);
    // A smart object's contents opened for editing in their own tab: unsaved, no file, nothing to undo.
    void openContents(const Document& contents);
    // The edits so far count as saved (a smart object's tab, once they went back into the layer).
    void markSaved();

    // MARK: Type (TypeTool.swift): a click starts point text, a drag a paragraph box, a click on text edits it. The
    // draft is typed on the canvas and becomes (or redraws) a text layer when it's done.
    struct TextDraft {
        QUuid layerID; // Null for new text.
        QPointF origin; // New text's box, top left, in document pixels.
        std::optional<LayerTransform> transform; // An existing layer's.
        TextStyle style;
        int selectionStart = 0, selectionLength = 0; // What's selected in the editor; color and face apply to it.
    };
    const std::optional<TextDraft>& textDraft() const { return textDraft_; }
    void beginText(QPointF point, bool newLayer = false);
    void beginTextInRect(const QRectF& rect);
    void editActiveText();
    bool finishText(); // "New Text Layer" or "Edit Text"; empty new text makes nothing. False when it can't be applied.
    void cancelText();
    // The editor on the canvas: what was typed and selected (textDraftEdited; the editor isn't rebuilt).
    void editTextDraft(const TextStyle& style, int selectionStart, int selectionLength);
    // The Type bar: the draft's style (on its selection, for color and face), the selected text layer opened for
    // editing, or the next text's defaults. textChanged.
    void changeTextStyle(const std::function<void(TextStyle&, int selectionStart, int selectionLength)>& change);
    TextStyle currentTextStyle() const;
    QColor typeColor() const; // The selection's color, or the text's.
    void openTextColorPicker();
    // Where the draft sits on the canvas: its box in document pixels, and layer pixels per document pixel.
    QRectF textDraftRect() const;
    // Dragging the box's edges: point text becomes a box that holds and wraps it; at least 16 pixels a side.
    void setTextBoxRect(const QRectF& documentRect);
    double textDraftScale() const;

    // The picker's color shows on a layer as it moves (a shape's fill or stroke).
    bool pickerPreviewsLayer() const { return pickerShape_ && !pickerShape_->layerID.isNull(); }
    // Where a Shift-click paints a straight line from: the end of the last stroke on the same layer.
    std::optional<QPointF> shiftLineStart() const;

    // MARK: Layer effects (LayerEffects.swift). A pixel layer's Stroke, Drop Shadow, Color Overlay, Inner Shadow, Outer
    // Glow and Inner Glow, each listed under it in the Layers panel, selectable, hidden with its eye, and edited in a
    // panel bound to the layer that opened it until OK or Cancel.
    struct EffectRef {
        QUuid layerID;
        LayerEffectKind kind = LayerEffectKind::Stroke;
        friend bool operator==(const EffectRef&, const EffectRef&) = default;
    };
    bool canEditEffects() const; // The active layer has pixels.
    LayerEffects activeEffects() const;
    LayerEffects editingEffects() const; // Of the layer the open panel edits.
    std::optional<EffectRef> selectedEffect() const;
    const std::optional<EffectRef>& effectsEditing() const { return effectsEditing_; }
    // Adds the effect if the layer hasn't one ("Add Stroke"), and opens it for editing.
    void addEffect(LayerEffectKind kind);
    void selectEffect(LayerEffectKind kind, const QUuid& layerID, bool editing = false);
    void clearEffectSelection();
    // OK keeps the panel's changes; Cancel puts back only this panel's effect (removing a new one again).
    void finishEffectsEditing(bool commit);
    void setEffects(const LayerEffects& effects, const QUuid& layerID, const QString& name = QStringLiteral("Layer Effects"));
    // A change to the open panel's effects ("Edit Stroke"); a slider drag between beginEdit and endEdit is one step.
    void changeEffects(const std::function<void(LayerEffects&)>& change);
    bool canCopyEffect(LayerEffectKind kind, const QUuid& from, const QUuid& to) const;
    void copyEffect(LayerEffectKind kind, const QUuid& from, const QUuid& to); // Alt-drag onto another layer.
    void toggleEffect(LayerEffectKind kind, const QUuid& layerID);            // "Hide Stroke" / "Show Stroke"
    void removeSelectedEffect();
    // The effect's color in the Color Picker, previewed on the canvas while it's open.
    void openEffectColorPicker(LayerEffectKind kind);

    // MARK: Layer masks (LayerMask.swift). Layers and folders alike take one.
    bool canEditMask() const;
    // The mask is the target of painting and inverting, instead of the layer's pixels.
    bool isMaskSelected() const;
    // Image › Split Channels (and RGB Split's Split to Layers): the active layer becomes a folder of four gray layers,
    // Red, Green, Blue and Alpha, Red on top, for Export As › Channel Pack. Its mask and effects aren't carried over.
    bool canSplitChannels() const;
    void splitChannels();
    void selectLayerTarget(const QUuid& id, bool mask);
    void addLayerMask(bool revealing = true); // "Add Reveal-All Mask" / "Add Hide-All Mask"
    void toggleLayerMask();                    // Enable / Disable
    // Alt-click on a mask thumbnail: the canvas shows that mask alone, in grayscale, or the composite again. Targeting
    // the layer's pixels, or another layer, ends it.
    void toggleMaskAlone(const QUuid& id);
    void stopViewingMaskAlone();
    QUuid maskAloneLayerID() const; // Null for the ordinary composite.
    // Alt-dragging a mask thumbnail onto another layer: a copy of the mask where it sits on the document, replacing
    // the layer's own ("Copy Layer Mask" / "Replace Layer Mask").
    bool canCopyMask(const QUuid& source, const QUuid& target) const;
    void copyMask(const QUuid& source, const QUuid& target);
    // The chain between a layer and its mask: linked they move together, unlinked each transforms on its own.
    void toggleMaskLink(const QUuid& id);      // "Unlink Layer Mask" / "Link Layer Mask"
    void deleteLayerMask();
    // Image › Adjustments › Invert (Ctrl+I): the layer's pixels, or its mask when that's the target.
    bool canInvert() const;
    void invertPixels();
    // MARK: Image › Adjustments (Levels.swift, HueSaturation.swift, Filters.swift): one dialog at a time on the active
    // layer, previewed on the canvas from the untouched pixels and applied by OK as one undo step, inside the selection.
    enum class HueSample { Replace, Add, Remove };
    struct AdjustmentEdit {
        QUuid layerID;
        QImage original;
        QTransform pixelToDocument;
        std::optional<SelectionClip> clip;
        AdjustmentSettings settings;
        bool preview = true;
        QImage shown; // The previewed pixels; null shows the layer's own.
        LevelsHistogram histogram{};
        // What a click on the canvas does while the dialog is open: one of Levels' or Hue/Saturation's eyedroppers,
        // or Hue/Saturation's targeted drag.
        std::optional<LevelsSample> levelsSample;
        std::optional<HueSample> hueSample;
        bool hueTargeting = false;
        // Editing an adjustment layer's settings rather than a layer's pixels: each change goes straight into the
        // layer, as one undo step from opening to OK, and `original` is what's under it, for Levels' histogram.
        bool layerEdit = false;
        QJsonObject originalRecord;
        // A filter's: the layer as it opened (its pixels, which `original` pads out for a blur to spread into, and its
        // placement), which of its sides are at the canvas's edge, and Vignette's frame on an empty layer.
        qint64 layerKey = 0;
        QImage layerImage;
        LayerTransform layerTransform;
        std::optional<LayerTransform> transform; // `original`'s placement once padded.
        int grownMargin = 0;
        int canvasSides = 0;
        bool startedEmpty = false;
        std::optional<QRectF> frame;
        bool failed = false; // Content-Aware Fill found nothing to draw from.
        bool previewScaled = false;
        QImage subject, depth; // Rim Light's and Volumetric Light's, found as it opened.
        bool finding = false;  // A model is still looking for them; the layer's transparency stands in meanwhile. // `shown` is a smaller copy, which OK makes again at full size.
        CameraRawView cameraRaw; // Camera Raw's panel and canvas tools.
    };
    // Layer › New Adjustment Layer: above the active layer, named for its kind ("New Levels Adjustment"); Gradient Map
    // runs from the foreground to the background color, Grain gets a pattern of its own. Returns the new layer.
    QUuid addAdjustmentLayer(AdjustmentKind kind);
    // The settings of an adjustment layer this port draws, or none.
    std::optional<AdjustmentSettings> layerAdjustment(const QUuid& id) const;
    // Layer › Edit Adjustment… or a double-click: the panel for the active adjustment layer (not Invert's, which has none).
    bool canEditLayerAdjustment() const;
    bool beginLayerAdjustmentEdit(const QUuid& id);
    // A visible pixel layer, alone in the panel, not its mask, and a selection that holds something.
    bool canAdjustColors() const;
    bool beginAdjustment(AdjustmentKind kind);
    // Filter menu: the same, for a filter (Vignette also on an empty layer, which it frames the canvas on).
    bool canFilter(AdjustmentKind kind) const;
    // Edit › Content-Aware Fill…: a pixel layer with no mask, and a selection that holds something.
    bool canContentAwareFill() const;
    // Filter › Last Filter (Ctrl+Alt+F): the last filter applied, again, with its settings and no panel.
    std::optional<AdjustmentKind> lastFilter() const { return lastFilter_ ? std::optional(lastFilter_->kind) : std::nullopt; }
    bool canRepeatLastFilter() const;
    void repeatLastFilter();
    // Progressive Blur's line ends and RGB Split's Radial center, dragged on the canvas (document coordinates).
    void moveProgressiveBlur(std::optional<QPointF> start, std::optional<QPointF> end);
    // Volumetric Light: the light moved to a document point, clicked or dragged on the canvas.
    // Looks for the open Rim Light's or Volumetric Light's subject and depth again: a model has just arrived.
    void refindSubject();
    void moveVolumetricLight(QPointF point);
    void moveRGBSplitCenter(QPointF point);
    const AdjustmentEdit* adjustmentEdit() const { return adjustment_ ? &*adjustment_ : nullptr; }
    // MARK: Camera Raw's panel (CameraRaw.swift, CameraRawReset.swift): a section's eye, putting one back to its
    // defaults, the panel's own view state, the white balance's Auto and the canvas tools.
    void setCameraRawGroupShown(CameraRawGroup group, bool shown);
    void resetCameraRaw(CameraRawGroup group);
    // Changes what the panel shows (a page, a tool, the clipping views), redrawing the preview when that changes it.
    void updateCameraRawView(const std::function<void(CameraRawView&)>& change);
    // White Balance › Auto: the mode set at once, Temperature and Tint once the layer's average is known.
    void applyCameraRawAutoWhiteBalance();
    // The armed canvas tool at a document point: an eyedropper's sample, a point color, or a targeted drag.
    bool cameraRawCanvasPress(QPointF documentPoint);
    void cameraRawCanvasDrag(QPointF documentPoint);
    void cameraRawCanvasRelease();
    // The previewed RGB under the pointer, for the panel's readout; none outside the layer.
    void updateCameraRawReadout(std::optional<QPointF> documentPoint);
    void updateAdjustment(const AdjustmentSettings& settings, bool preview);
    // OK: the adjustment at full size into the layer, "Levels", "Curves" and so on. Settings that change nothing record nothing.
    void commitAdjustment();
    void cancelAdjustment();
    // Volumetric Light's Extract Depth: closes the filter and adds the depth the haze goes by as a "Depth" layer above,
    // white near and black far. Once the depth model has answered.
    bool canExtractDepth() const;
    bool extractDepth();
    // Levels' Auto buttons and eyedroppers (on the layer's own pixel under a document point).
    void autoLevelsAdjustment(LevelsAuto mode);
    bool sampleLevelsAdjustment(QPointF documentPoint, LevelsSample mode);
    // Hue/Saturation's eyedroppers and targeted drag, with the color the canvas shows there.
    bool sampleHueRange(const QColor& color, HueSample mode);
    // Picks the range that owns the color and returns it; saturation (or hue) is then dragged by `targetHueDrag`.
    std::optional<ColorRange> beginHueTargeting(const QColor& color);
    void dragHueTargeting(double viewDelta, bool adjustsHue);
    void endHueTargeting() { hueTarget_.reset(); }
    void setAdjustmentSampler(std::optional<LevelsSample> levels, std::optional<HueSample> hue, bool targeting);
    // A click on the canvas armed by the dialog.
    bool adjustmentSamplerArmed() const;

    // Painting a mask, the palette is black (hide) and white (reveal); the foreground is white when this is set.
    bool maskPaintsWhite() const { return maskPaintWhite_; }
    // What the swatches show: the palette, or black and white while a mask is the target.
    QColor paletteColor(bool background) const;
    // Create / Release Clipping Mask on the selected layers (Alt+Ctrl+G).
    bool canToggleSelectedClipping() const;
    bool releasesSelectedClipping() const;
    void toggleSelectedClipping();

    // MARK: Selections (Selection.swift, SelectionEdits.swift). The selection is part of the document, so undo covers it.
    const std::optional<Selection>& selection() const;
    bool canEditSelection() const { return document_.has_value() && !brush_; }
    // An outline being drawn, in document pixels: the Marquee's four corners (from `anchor`), the Lasso's points.
    struct LassoDraft {
        QList<QPointF> points;
        std::optional<QPointF> cursor; // The Polygonal Lasso's rubber-band end.
        SelectionMode mode = SelectionMode::Replace;
        OutlineKind kind = OutlineKind::Freehand;
        std::optional<QPointF> anchor; // The Marquee's starting corner (or center), whole pixels.
    };
    const std::optional<LassoDraft>& lassoDraft() const { return lassoDraft_; }
    // The status bar's "Selection W × H px": the Marquee being dragged, or the selection's box on the canvas.
    std::optional<QSize> selectionSize() const;
    std::optional<int> selectionFeather() const; // Whole pixels, when the selection is feathered.
    // The options bar's choices; the Marquee and Lasso remember their shapes while the app runs.
    SelectionMode selectionModeChoice = SelectionMode::Replace;
    OutlineKind marqueeKind = OutlineKind::Rectangle;
    OutlineKind lassoKind = OutlineKind::Freehand;
    bool selectionAntialiased = true;
    int selectionModifyAmount = 5; // Size in the options bar, for Expand / Contract / Feather.
    // Shift adds, Alt (with or without Shift) subtracts; otherwise the options bar's mode.
    SelectionMode selectionMode(bool shift, bool alt) const {
        return alt ? SelectionMode::Subtract : shift ? SelectionMode::Add : selectionModeChoice;
    }
    // What the options bar highlights: an outline in progress keeps its starting mode.
    SelectionMode displayedSelectionMode(bool shift, bool alt) const { return lassoDraft_ ? lassoDraft_->mode : selectionMode(shift, alt); }
    void beginLasso(QPointF point, SelectionMode mode, OutlineKind kind);
    // Marquee drag, in whole pixels: `square` evens the sides, `fromCenter` grows the box about the anchor.
    void dragMarquee(QPointF point, bool square, bool fromCenter);
    void moveMarqueeAnchor(QPointF anchor); // Space held: the box moves without changing size.
    void extendLasso(QPointF point);        // Points closer than a quarter pixel are skipped.
    void moveLassoCursor(std::optional<QPointF> point);
    void removeLastLassoPoint();            // Backspace in the Polygonal Lasso.
    void cancelLasso();
    // Closes the outline and combines it with the selection. A click that encloses nothing deselects in New mode.
    void finishLasso();
    void applySelection(const QPainterPath& shape, SelectionMode mode, const QString& name);
    void setSelection(const std::optional<Selection>& value, const QString& name);
    void selectAll();
    void deselect();
    void invertSelection();
    // Dragging inside the selection in New mode moves the outline (never pixels): one undo step a drag.
    bool canMoveSelection(QPointF point) const;
    bool beginSelectionMove();
    void moveSelection(QPointF offset); // From the drag's start, in whole pixels; not re-clipped.
    void endSelectionMove();
    bool isMovingSelection() const { return selectionMoveOrigin_.has_value(); }
    const std::optional<Selection>& selectionMoveOrigin() const { return selectionMoveOrigin_; }
    void nudgeSelection(double dx, double dy);
    // Ctrl-drag with a selection tool (Ctrl-Alt duplicates): the selected pixels move in whole pixels, the outline
    // with them, as one "Move Pixels" or "Duplicate Pixels" undo step. Ctrl-arrow nudges them.
    bool canMovePixels() const;
    bool beginPixelMove(bool duplicate = false);
    void movePixels(QPointF offset); // From where the move began.
    void finishPixelMove();
    void cancelPixelMove();
    bool isMovingPixels() const { return pixelMove_.has_value(); }
    void nudgePixels(double dx, double dy);
    // The outline as the canvas shows it: during a pixel move, where the pixels are.
    std::optional<Selection> displayedSelection() const;
    bool canModifySelection() const;
    void expandSelection(int amount);   // 1–500, "Expand Selection"
    void contractSelection(int amount); // "Contract Selection"; past the middle leaves an empty selection
    void featherSelection(int amount);  // Adds to the feather, up to 250
    // Delete with a selection: pixels become transparent; on a mask the selection fills with the background color.
    bool canClearSelectedPixels() const;
    void clearSelectedPixels();
    // The selection's coverage for an edit; nullopt with no selection.
    std::optional<SelectionClip> currentSelectionClip() const;
    // `layer` with the selected pixels taken out, as Delete would leave it.
    std::optional<Layer> withoutSelectedPixels(const Layer& layer) const;
    void mergeFloating(const TransformEdit& edit);

    // MARK: Edit, Image and Layer menu commands (SelectionEdits.swift, SelectionClipboard.swift, MaskTracing.swift,
    // LayerMerge.swift, LayerFlip.swift, CanvasRotation.swift)
    bool canEditPixels() const { return canPaint(); }
    // Fills the selection (the whole canvas without one) with the foreground or background color: "Fill", or on a
    // mask "Fill Mask". Alt+Backspace and Ctrl+Backspace.
    void fillSelection(bool background);
    // Ctrl-click a thumbnail: the layer's pixels at least half opaque, or its mask's black areas, become the selection.
    bool canLoadLayerSelection() const;
    bool canLoadMaskSelection() const;
    void loadLayerSelection(const QUuid& id, SelectionMode mode = SelectionMode::Replace);
    void loadMaskSelection(const QUuid& id, SelectionMode mode = SelectionMode::Replace);
    // Select › Subject: the subject in the canvas as it's shown, outlined as a selection: the same shape Remove
    // Background masks out. Found off the main thread; `subjectSelected` says when it's done.
    bool canSelectSubject() const;
    void selectSubject(SelectionMode mode = SelectionMode::Replace);
    bool isSelectingSubject() const { return selectingSubject_ != nullptr; }
    // The Magic tool (MagicWand.swift, ObjectSelection.swift). Wand selects pixels like the clicked one, at once;
    // Object selects the object under the click, found off the main thread (`objectSelected` says when it's done).
    // Both combine with the selection by `mode`, one undo step, and a click that finds nothing deselects in New mode.
    WandMode wandMode() const { return wandMode_; }
    void setWandMode(WandMode mode); // Tab, or the options bar.
    WandSettings wandSettings;
    // MARK: Automation (EditorAutomation.swift): what AI apps do over MCP, each one undo step named as the tools'.
    // New text with its box's top left at `origin` ("New Text Layer"); false when it couldn't be made.
    bool addTextLayerAt(QPointF origin, const TextStyle& style);
    // A rectangle or ellipse filling `rect` ("Rectangle 1"…); false when it couldn't be made.
    bool addShapeLayerIn(ShapeKind kind, const QRectF& rect, const QColor& color);
    // A Brush stroke through `points` with `settings`, leaving the Brush's own settings as they were. Why it was
    // refused, or empty.
    QString paintStrokeThrough(const QList<QPointF>& points, const BrushSettings& settings);

    // Select › Color Range (ColorRangeSelection.swift): every pixel near the colors clicked on the canvas, anywhere in the
    // image. The panel shows the selection live; OK keeps it as one undo step, Cancel puts back the one there was.
    struct ColorRangeEdit {
        static constexpr double minFuzziness = 0, maxFuzziness = 200;
        double fuzziness = 40;
        bool invert = false;
        HueSample sampleMode = HueSample::Replace; // What a click does without Shift or Alt.
        QList<std::array<uchar, 3>> include, exclude;
        QImage image;    // The image as shown, at document size: what the colors are matched against.
        QImage preview;  // The selection in black and white (Grayscale8, document size); null until a color is picked.
        QString error;
        std::optional<Selection> original;
        bool hasColors() const { return !include.isEmpty(); }
    };
    bool canSelectColorRange() const;
    void beginColorRange();
    const std::optional<ColorRangeEdit>& colorRange() const { return colorRange_; }
    // A click on the canvas while the panel is open; Shift adds the color and Alt takes it away, whichever eyedropper
    // is chosen. False when there's no color there.
    bool sampleColorRange(QPointF point, bool shift, bool alt);
    void setColorRangeFuzziness(double value);
    void setColorRangeInvert(bool on);
    void setColorRangeSampleMode(HueSample mode);
    void commitColorRange();
    void cancelColorRange();
    ObjectSelectionSettings objectSelectionSettings;
    void magicWand(QPointF point, SelectionMode mode);
    void selectObject(QPointF point, SelectionMode mode);
    bool isSelectingObject() const { return selectingObject_ != nullptr; }
    // What the sampling tools read, at the document's size (or just `region` of it, in document pixels): the active
    // layer's own pixels (without its mask; a folder or blank layer reads as transparent), it and the visible layers
    // below it as the canvas shows them, or every visible layer. Premultiplied.
    QImage sampledPixels(SampleLayers sample, const QRect& region = {}) const;
    // The color under a document pixel read that way; none off the canvas or where it is clear.
    std::optional<QColor> sampledColor(QPoint pixel, SampleLayers sample) const;
    // Image › Rotate Canvas and Flip Canvas: every layer, the selection and the guides turn with it, nothing resampled.
    void rotateCanvas(bool clockwise);
    void flipCanvas(bool horizontally);
    // Layer › Flip: the selected layer about its middle, or several (a folder's contents) about their box's.
    void flipLayers(bool horizontally);
    // Ctrl+E: one layer with the one beneath it, several selected layers together, or a folder's contents.
    bool canMergeLayers() const;
    QString mergeTitle() const; // "Merge Down", "Merge Layers" or "Merge Group"
    void mergeLayers();
    // Layer › Convert to 16-Bit / 8-Bit (DeepLayers.swift): the selected pixel layers, and those in selected folders, as
    // one step. To 16 bits the pixels stay as they are and later edits keep the precision; a blank layer becomes clear
    // 16-bit pixels over the canvas. To 8 bits they're dithered down, halving their memory and file size.
    bool canConvertToSixteenBit() const;
    bool canConvertToEightBit() const;
    void convertLayers(bool toSixteenBit);
    // Copy and Paste. Pixels copied here go back where they came from; Copy with no selection copies the layers.
    struct PixelClipboard {
        QImage image;
        QPoint origin;
    };
    bool canCopyPixels() const;
    bool canCopyMerged() const;
    bool canCopyLayer() const;
    // The active layer's pixels (or its mask as gray) as they sit on the canvas, inside the selection.
    std::optional<PixelClipboard> renderSelectedPixels() const;
    // Every visible layer as the canvas shows them, inside the selection.
    std::optional<PixelClipboard> renderMergedPixels() const;
    // Each returns the pixels copied (for the system clipboard), or a null image when layers were copied.
    std::optional<QImage> copySelection();
    std::optional<QImage> copyMergedSelection();
    std::optional<QImage> cutSelection();
    bool hasCopy() const { return pixelClipboard_.has_value() || layerClipboard().has_value(); }
    void forgetCopy(); // Something else was copied since.
    void paste();      // What Copy kept here.
    void pasteImage(const QImage& image); // From another app: centered.
    // Layers dragged here from another project (folders with what they hold), one "Paste" step here.
    void receiveLayers(const EditorSession& source, const QList<QUuid>& ids);
    // Ctrl+J: the selection's pixels as a new layer in place; with no selection, Duplicate Layer.
    void layerViaCopy();

    // MARK: Image › Canvas Size, Image Size and Trim (CanvasSize.swift, CanvasResizer.swift, ImageResizer.swift,
    // ImageTrim.swift)
    // The canvas grows or shrinks around `anchor` (0–8, row-major from the top left); artwork isn't scaled, and what
    // falls outside stays there. Added canvas is filled with `fill` as a "Canvas Extension" layer at the bottom.
    // `offset`, when given, moves the content by exactly that much instead (Trim, Crop).
    bool resizeCanvas(int width, int height, int anchor = 4, std::optional<QColor> fill = std::nullopt,
                      std::optional<QPointF> offset = std::nullopt, const QString& label = QStringLiteral("Canvas Size"));
    // Every layer resampled to the new size, each into an upright box; masks with them. With the same pixel size only
    // the resolution changes.
    bool resizeImage(int width, int height, double resolution, Sampling sampling = Sampling::High);
    enum class TrimBasis { TransparentPixels, TopLeftColor, BottomRightColor };
    struct TrimOptions {
        TrimBasis basis = TrimBasis::TransparentPixels;
        bool top = true, bottom = true, left = true, right = true;
        int tolerance = 0;
    };
    // What Trim keeps of the flattened canvas; empty when nothing would remain.
    QRect trimRect(const TrimOptions& options) const;
    bool trim(const TrimOptions& options);

    // MARK: Guides, the layout grid, rulers and View › Snap To (Guides.swift). The view options are the person's,
    // not the project's: the window keeps them in its settings.
    enum class ViewOption { Grid, Guides, Rulers, Snap, SnapToGuides, SnapToGrid, SnapToLayers, SnapToDocumentBounds, LockGuides, Distances, TransformControls };
    bool viewOption(ViewOption option) const;
    void setViewOption(ViewOption option, bool on);
    // View › CMYK (CMYK.swift): Proof Colors shows the canvas as printing through the profile would, on white paper;
    // Gamut Warning marks gray what it can't print as it is. Turning either on picks the chosen profile when there's none.
    bool proofsColors() const { return proofsColors_; }
    void setProofsColors(bool on);
    bool showsGamutWarning() const { return showsGamutWarning_; }
    void setShowsGamutWarning(bool on);
    const std::optional<CmykProfile>& proofProfile() const { return proofProfile_; }
    void setProofProfile(const std::optional<CmykProfile>& profile); // Chosen for the next time too.
    // The lookup the canvas goes through now; empty when it shows the document's own colors.
    QByteArray proofLookup() const;
    const LayoutGrid& layoutGrid() const { return layoutGrid_; }
    const GridAppearance& gridAppearance() const { return gridAppearance_; }
    void setLayoutGrid(const LayoutGrid& grid, const GridAppearance& appearance);
    // Grid Settings… shows its choices on the canvas before OK, with the grid on or off.
    void previewGrid(std::optional<std::pair<LayoutGrid, GridAppearance>> preview);
    std::optional<std::pair<LayoutGrid, GridAppearance>> visibleGrid() const;
    bool canEditGuides() const;
    bool canClearGuides() const;
    // The guides as shown, with a drag in progress.
    QList<Guide> displayedGuides() const;
    const std::optional<GuideDrag>& guideDrag() const { return guideDrag_; }
    // Guides snap to the grid, other guides, the canvas and layers within `tolerance` document pixels.
    void beginGuideCreation(Qt::Orientation axis, double position, double tolerance); // From a ruler.
    void beginGuideMove(const Guide& guide);
    void moveGuideDrag(double position, double tolerance);
    // `remove`: let go over a ruler, which drops a new guide and deletes a moved one.
    void finishGuideDrag(bool remove);
    void cancelGuideDrag();
    void clearGuides();
    void addGuide(Qt::Orientation axis, double position);
    // What moves, crops and guides snap to, as View › Snap and Snap To say.
    void alignmentSnapTargets(const QSet<QUuid>& moving, bool includeCenters, QList<double>& xs, QList<double>& ys) const;
    double snappedGuidePosition(double position, Qt::Orientation axis, const QUuid& excluding, double tolerance) const;

    // MARK: Crop tool (Crop.swift)
    // The frame while the Crop tool is chosen: it starts at the selection's bounds, or else the whole canvas. Without
    // one (after Cancel) the tool shows the canvas.
    const std::optional<QRectF>& cropRect() const { return cropRect_; }
    QRectF visibleCropRect() const;
    void setCropRect(const QRectF& rect);
    const QString& cropRatioChoice() const { return cropRatioChoice_; }
    // "Free", "Canvas" or "w:h"; the frame takes the new shape around its middle.
    void setCropRatioChoice(const QString& choice);
    std::optional<double> cropRatio() const;
    void startCrop();  // The Crop tool was chosen.
    void cancelCrop();
    bool commitCrop(); // "Crop": the canvas becomes the frame; artwork outside it stays, as Canvas Size leaves it.
    void cropSnapTargets(QList<double>& xs, QList<double>& ys) const;

    // MARK: Swatches and global colors (Swatches.h): named colors kept with the document. A global swatch's paths
    // change with it. Each is one undo step.
    QList<ColorSwatch> documentSwatches() const;
    QString addSwatch(const QColor& color, bool global = false, const QString& name = {}); // "Add ColorSwatch"
    void removeSwatch(const QString& id);                     // "Delete ColorSwatch"; its paths keep the color
    void renameSwatch(const QString& id, const QString& name); // "Rename ColorSwatch"
    void setSwatchGlobal(const QString& id, bool global);      // "Global Color"
    void setSwatchColor(const QString& id, const QColor& color); // "Edit ColorSwatch": its paths follow when global
    // On the selected path's fill (or stroke), tied to the swatch when global; with no path selected, the
    // foreground color (or, for `fill` false, the background).
    void useSwatch(const QString& id, bool fill);

    // MARK: Symbols (Symbols.h): instances that stay alike; edit one and the others follow.
    bool canCreateSymbol() const;
    void createSymbol();                       // "Create Symbol": the selected layers in a folder that is an instance
    void placeSymbol(const QString& id);       // "Place Symbol": another instance, a little down and right
    bool canDetachSymbol() const;
    void detachSymbol();                       // "Detach Symbol": the active instance becomes a plain folder
    QString activeSymbol() const;              // The symbol of the instance holding the active layer; empty for none
    void renameSymbol(const QString& id, const QString& name);
    QList<Symbols::Entry> documentSymbols() const;

    // MARK: Colors (ColorPalette.swift). The foreground color is the Brush's.
    QColor foregroundColor() const { return brushSettings_.color; }
    QColor backgroundColor() const { return backgroundColor_; }
    bool canEditPalette() const { return !brush_ || gradient_; }
    void setPaletteColor(const QColor& color, bool background);
    void swapPaletteColors();  // X
    void resetPaletteColors(); // D: black and white
    // The Color Picker on a swatch: one at a time; the canvas samples into it while it's open.
    ColorPickerState* colorPicker() const { return colorPicker_.get(); }
    void openColorPicker(bool background);
    void closeColorPicker(bool commit);
    void sampleIntoColorPicker(const QColor& color);
    // The Eyedropper (and Alt with the Brush): into the open Color Picker, or else the foreground color.
    void sampleForeground(const QColor& color);
    // The Eyedropper's Sample Ring: the new color over the old one around the pointer while sampling.
    bool showsSampleRing() const { return showsSampleRing_; }
    void setShowsSampleRing(bool shows);
    // Which layers the Eyedropper (and Alt-sampling on the canvas) reads.
    SampleLayers eyedropperSample() const { return eyedropperSample_; }
    void setEyedropperSample(SampleLayers sample);

    // Where a new layer goes: just above the active layer, or at the top of an active folder.
    static int newLayerIndex(const Document& document);
    // A layer put between a clipping base and its clipped layers joins the clipping group.
    static void adoptClipping(const QUuid& id, QList<Layer>& layers);
    // Clipped layers whose base is no longer just below them are released.
    static void releaseDetachedClipping(QList<Layer>& layers);

signals:
    void documentChanged();
    void fileChanged();
    void saveFinished(const QString& error);
    // The open project changed on disk while there's unsaved work here: revert or keep is the person's call.
    void externalChange();
    void gifChanged(); // A GIF layer's frames, or the one it shows.
    void colorRangeChanged(); // Select › Color Range opened, closed, or its colors or settings changed.
    void activeLayerChanged();
    void layerListChanged(); // Folders opened or closed: only the panel's list changes.
    void canvasPreviewChanged(); // What the canvas shows changed without the document changing (previews).
    void overlayChanged();       // Transform box, snap lines.
    void brushPainted(const QRectF& documentRect); // A stroke in progress changed this part of the canvas.
    void paintRefused(const QString& message);
    // Something else that can't be done to the layer as it is, explained in an alert.
    void actionRefused(const QString& title, const QString& message);
    void subjectSelected();
    void objectSelected();
    void wandModeChanged();
    void gradientChanged(); // The settings, or a gradient started, moved or ended.
    void shapeChanged();    // The kind, the settings, or the draft.
    void vectorChanged();   // The Pen's draft or style, or the Node tool's selection or drag.
    void textChanged();     // A draft began or ended, or its style changed from outside the editor.
    void textDraftEdited(); // The editor changed the draft.
    void cameraRawReadoutChanged();
    void brushSettingsChanged();
    void paletteChanged();
    void colorPickerChanged(); // Opened, closed, or its color moved.
    void selectionDraftChanged(); // The outline being drawn changed.
    void cropChanged();           // The crop frame or its ratio changed.
    void viewOptionsChanged();    // Grid, guides, rulers or snapping switched, or the grid's settings.
    void adjustmentChanged();     // An adjustment dialog opened, closed, or its settings changed.
    void effectsChanged();        // The effect selection or the one being edited changed.

private:
    std::optional<Document> document_;
    QFutureWatcher<QString>* saveWatcher_ = nullptr;
    std::function<void()> finishSave_;
    class ProjectWatcher* watcher_ = nullptr;
    Document savable() const;
    bool lastImportWasRaw_ = false;
    std::optional<CmykProfile> lastImportCmyk_;
    History history_;
    QString filePath_;
    int savedPosition_ = 0;
    std::optional<Document> editStart_;
    QString editLabel_;
    int editDepth_ = 0;
    QUuid opacityEditLayer_;
    std::optional<BlendMode> blendPreview_;
    QSet<QUuid> collapsed_;
    QSet<QUuid> selected_; // Meaningful only while it holds the active layer.
    std::optional<TransformEdit> transform_;
    std::optional<AdjustmentEdit> adjustment_;
    std::optional<AdjustmentSettings> lastFilter_;
    std::optional<EffectRef> effectSelection_, effectsEditing_;
    std::optional<LayerEffects> effectsEditingOriginal_;
    std::optional<LayerEffectKind> pickerEffect_; // The Color Picker is open on this effect's color.
    // The Color Picker is open on a shape's fill or stroke; a null layer is the next shape's stroke.
    struct ShapePick {
        bool fill = true;
        QUuid layerID;
    };
    std::optional<ShapePick> pickerShape_;
    std::optional<TextDraft> textDraft_;
    TextStyle textDefaults_;
    bool pickerText_ = false; // The Color Picker is on the text's color.
    ShapeKind shapeKind_ = ShapeKind::Rectangle;
    ShapeToolSettings shapeSettings_;
    std::optional<ShapeDraft> shapeDraft_;
    std::optional<PenDraft> penDraft_;
    struct VectorPick {
        bool fill = true;
        QUuid layerID; // Null: the Pen's style.
        int index = -1, stop = -1;
    };
    std::optional<VectorPick> pickerVector_;
    QUuid vectorStyleEditLayerID_;
    void closeVectorColorPicker(bool commit);
    static void setVectorColor(VectorStyle& style, const VectorPick& pick, const QColor& color);
    VectorStyle penStyle_ = [] {
        VectorStyle style;
        VectorStroke stroke;
        stroke.paint = VectorPaint::solid(Qt::black);
        stroke.width = 2;
        stroke.cap = Qt::RoundCap;
        stroke.join = Qt::RoundJoin;
        style.strokes.append(stroke);
        return style;
    }();
    QList<NodeRef> selectedNodes_;
    struct NodeDrag {
        QUuid layerID;
        VectorPath start, path;  // Document pixels, before and as dragged.
        QPointF from;
        std::optional<NodeRef> handle; // Dragging one handle; otherwise the selected anchors (or the whole path).
        bool whole = false;
    };
    std::optional<NodeDrag> nodeDrag_;
    struct ArtboardDrag {
        QUuid id;
        QPointF from;
        Qt::Edges edges;
        QRectF start, rect;
    };
    std::optional<ArtboardDrag> artboardDrag_;
    void applyArtboardDrag(Document& doc, const ArtboardDrag& drag) const;
    std::optional<QPointF> vectorSnap_;
    void storeNodePath(const QUuid& layerID, const VectorPath& path, const QString& label);
    // The fill last picked in the bar, and the foreground it was picked under: the next shape's fill until that changes.
    std::optional<std::pair<QColor, QColor>> shapeFillChoice_;
    QUuid shapeStyleEditLayerID_;
    QColor nextShapeFill() const;
    void changeLiveShape(const std::function<void(ShapeStyle&, LayerTransform&)>& change);
    void applyShapeColor(const QColor& color, bool fill, const QUuid& layerID);
    void closeShapeColorPicker(bool commit);
    // Scaling a shape draws it again at its new size; a scaled line becomes plain pixels.
    void redrawScaledShape(Layer& layer) const;
    // The subject (and depth) a model is finding for the open Rim Light or Volumetric Light, off the main thread.
    struct Found {
        QImage subject, depth;
    };
    QFutureWatcher<Found>* finding_ = nullptr;
    QFutureWatcher<QImage>* selectingSubject_ = nullptr;
    QFutureWatcher<TracedOutline>* selectingObject_ = nullptr;
    WandMode wandMode_ = WandMode::Wand;
    void findSubject();
    void takeFound(const Found& found);
    void commitBackgroundMask(const AdjustmentEdit& job);
    void renderCameraRawPreview(AdjustmentEdit& edit);
    FilterSettings filterSettings_; // The filters' settings as last applied, which each opens with.
    void growForFilter(AdjustmentEdit& edit);
    struct HueTarget { ColorRange range; RangeAdjustment start; };
    std::optional<HueTarget> hueTarget_;
    void renderAdjustmentPreview();
    bool transformDuplicate_ = false;
    QList<double> snapX_, snapY_;
    std::optional<std::pair<int, qint64>> pendingOpacityDigit_;
    BrushSettings brushSettings_;
    QColor backgroundColor_ = Qt::white;
    bool showsSampleRing_ = true;
    QUuid maskTarget_;
    bool maskPaintWhite_ = false;
    std::unique_ptr<ColorPickerState> colorPicker_;
    bool brushErasing_ = false;
    std::shared_ptr<BrushStroke> brush_;
    std::shared_ptr<WarpStroke> warp_;
    struct PixelMove {
        QUuid layerID, floatingID;
        QImage lifted;  // The selected pixels as the canvas shows them,
        QPoint origin;  // placed here in document pixels.
        Layer cleared;  // The layer without them (or as it was, duplicating).
        Selection outline;
        QPoint offset;
        bool duplicate = false;
    };
    std::optional<PixelMove> pixelMove_;
    QUuid maskAloneID_;
    QString brushLabel_; // The undo name of the stroke under way, when not the Brush's own.
    SpotHealingMode spotHealingMode_ = SpotHealingMode::ContentAware;
    SampleLayers spotHealingSample_ = SampleLayers::Current;
    SampleLayers blurSample_ = SampleLayers::Current;
    SampleLayers eyedropperSample_ = SampleLayers::All;
    BlurToolMode blurMode_ = BlurToolMode::Liquify;
    CloneSettings cloneSettings_;
    std::optional<QPointF> cloneSource_, cloneOffset_;
    void commitStroke(const std::shared_ptr<BrushStroke>& stroke, const QString& label);
    void finishWarp();
    // A pending gradient paints into brush_.
    std::optional<GradientLine> gradient_;
    GradientSettings gradientSettings_;
    void refreshGradient();
    std::optional<QPointF> brushAnchor_, brushPointer_;
    double brushPressure_ = 1;
    std::optional<std::pair<QPointF, QUuid>> lastBrushPoint_;
    std::optional<LassoDraft> lassoDraft_;
    std::optional<QRectF> cropRect_;
    QString cropRatioChoice_ = QStringLiteral("Free");
    bool showsGrid_ = false, showsGuides_ = true, showsRulers_ = false;
    bool snapToGuides_ = true, snapToGrid_ = false, snapToLayers_ = true, snapToDocumentBounds_ = true;
    bool locksGuides_ = false;
    bool showsDistances_ = false;
    bool showsTransformControls_ = true;
    bool proofsColors_ = false, showsGamutWarning_ = false;
    std::optional<CmykProfile> proofProfile_;
    std::optional<std::pair<QUuid, QImage>> moviePreview_;
    std::optional<ColorRangeEdit> colorRange_;
    void updateColorRange();
    bool extrasHideGuides_ = false;
    std::optional<Selection> hiddenSelectionEdges_;
    QList<DistanceLine> distanceLines_;
    QList<QRectF> layerBoxes(const QSet<QUuid>& excluding) const;
    LayoutGrid layoutGrid_;
    GridAppearance gridAppearance_;
    std::optional<std::pair<LayoutGrid, GridAppearance>> gridPreview_;
    std::optional<GuideDrag> guideDrag_;
    struct DistortPreview {
        DistortWarp::Corners corners;
        LayerTransform transform;
        Layer layer; // As warped.
    };
    mutable QHash<QUuid, DistortPreview> distortPreviews_;
    void commitDistort(const TransformEdit& edit);
    void applyDistortPreview(Document& shown) const;
    void moveAlignmentItems(const QList<AlignmentItem>& items, const QList<QPointF>& offsets, const QString& label);
    std::optional<PixelClipboard> pixelClipboard_;
    // Layers copied whole, shared by every open project so they paste into another: their values with whatever's
    // inside the folders among them, bottom to top, and the project they came from (where Paste duplicates them in
    // place instead).
    struct CopiedLayers {
        QUuid documentID;
        QList<QUuid> roots;
        QList<Layer> layers;
    };
    static std::optional<CopiedLayers>& layerClipboard();
    void copyLayersWhole(const QList<QUuid>& ids);
    void pasteLayers(const CopiedLayers& copied);
    QList<QUuid> wholeLayerIDs() const; // Selected layers, leaving out any inside a selected folder.
    void addPixelLayer(const QImage& image, QPoint origin, const QString& label, bool besideFolder);
    std::optional<Selection> selectionMoveOrigin_;
    void resizeSelection(double delta, const QString& name);
    void appendToBrush(QPointF point, double pressure);
    void resetEditing();
    void changed(); // Tell the interface the document changed (now, or at the end of an open step).
};

} // namespace pe
