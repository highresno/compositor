#pragma once

#include "document/Text.h"
#include "ui/Tools.h"

#include <QPointer>
#include <QWidget>
#include <optional>

class QCheckBox;
class QComboBox;
class QPushButton;
class QLabel;
class QStackedWidget;
class QToolButton;

namespace pe {

class EditorSession;
class FontPicker;
class NumberControl;
class SegmentedControl;
class ChoiceControl;

// The bar across the top with the current tool's title and options (ToolHeaderStyle.swift, BrushControls.swift).
// Tools whose options aren't ported yet show the title alone.
class ToolHeaderBar : public QWidget {
    Q_OBJECT
public:
    explicit ToolHeaderBar(QWidget* parent = nullptr);
    void setSession(EditorSession* session);
    void setTool(Tool tool);
    // A pen has been used: the pressure buttons appear, as in the original once a tablet is seen.
    void setPenSeen(bool seen);

signals:
    void selectionShapesChanged(); // The Marquee's shape, the Lasso's kind or the Magic tool's mode was switched.

private:
    QWidget* makeBrushControls();
    QWidget* makeSelectionControls();
    QWidget* makeCropControls();
    QWidget* makeMoveControls();
    QWidget* makeGradientControls();
    void syncGradient();
    QWidget* makeShapeControls();
    void syncShape();
    QWidget* makeVectorControls();
    QWidget* makeArtboardControls();
    void syncArtboard();
    void syncVector();
    QWidget* makeTypeControls();
    void syncType();
    void syncMove();
    void showAlignPopup();
    void syncBrush();
    void syncSelection();
    void syncCrop();
    void showCustomRatio();
    bool eventFilter(QObject* watched, QEvent* event) override;

    QPointer<EditorSession> session_;
    Tool tool_ = Tool::Idle;
    bool penSeen_ = false;
    QLabel* title_ = nullptr;
    QStackedWidget* pages_ = nullptr;
    QWidget* empty_ = nullptr;
    QWidget* brush_ = nullptr;
    SegmentedControl* brushMode_ = nullptr;
    NumberControl* size_ = nullptr;
    NumberControl* hardness_ = nullptr;
    NumberControl* opacity_ = nullptr;
    NumberControl* smoothing_ = nullptr;
    QToolButton* pressureSize_ = nullptr;
    QToolButton* pressureOpacity_ = nullptr;
    QCheckBox* antialias_ = nullptr;
    QLabel* maskNote_ = nullptr;
    // Spot Healing, Clone Stamp and the Blur tool share the Brush's bar.
    SegmentedControl* healMode_ = nullptr;
    SegmentedControl* blurMode_ = nullptr;
    QCheckBox* cloneAligned_ = nullptr;
    ChoiceControl* cloneSample_ = nullptr;
    ChoiceControl* healSample_ = nullptr;
    ChoiceControl* blurSample_ = nullptr;
    NumberControl* blurRadius_ = nullptr;
    // Marquee and Lasso.
    QWidget* selection_ = nullptr;
    SegmentedControl* marqueeShape_ = nullptr;
    SegmentedControl* lassoShape_ = nullptr;
    // The Magic tool: Wand or Object, and each mode's own options.
    SegmentedControl* wandMode_ = nullptr;
    QWidget* wandGroup_ = nullptr;
    class NumberControl* wandTolerance_ = nullptr;
    class QComboBox* wandSampleSize_ = nullptr;
    ChoiceControl* wandSample_ = nullptr;
    class QCheckBox* wandContiguous_ = nullptr;
    QWidget* objectGroup_ = nullptr;
    ChoiceControl* objectSample_ = nullptr;
    class NumberControl* objectEdge_ = nullptr;
    SegmentedControl* selectionMode_ = nullptr;
    QCheckBox* selectionAntialias_ = nullptr;
    QWidget* modifyGroup_ = nullptr;
    NumberControl* modifyAmount_ = nullptr;
    QLabel* emptyNote_ = nullptr;
    QWidget* deselect_ = nullptr;
    // Crop.
    QWidget* crop_ = nullptr;
    QWidget* eyedropper_ = nullptr;
    // The Gradient's bar.
    QWidget* gradient_ = nullptr;
    class SegmentedControl* gradientShape_ = nullptr;
    QWidget* gradientSwatch_ = nullptr;
    QComboBox* gradientStyle_ = nullptr;
    QCheckBox* gradientReverse_ = nullptr;
    class NumberControl* gradientOpacity_ = nullptr;
    QLabel* gradientMask_ = nullptr;
    QWidget* gradientPending_ = nullptr;
    // The Shape's bar.
    QWidget* shape_ = nullptr;
    SegmentedControl* shapeKind_ = nullptr;
    QLabel* shapeFillLabel_ = nullptr;
    QToolButton* shapeFill_ = nullptr;
    QWidget* shapeStrokeGroup_ = nullptr;
    QToolButton* shapeStroke_ = nullptr;
    NumberControl* shapeStrokeWidth_ = nullptr;
    QWidget* shapeLineGroup_ = nullptr;
    NumberControl* shapeLineWidth_ = nullptr;
    QComboBox* shapeLineStyle_ = nullptr;
    QComboBox* shapeLineCap_ = nullptr;
    QWidget* shapeRadiusGroup_ = nullptr;
    NumberControl* shapeRadius_ = nullptr;
    QCheckBox* shapeSmoothing_ = nullptr;
    // The Pen and Node bar.
    QWidget* vector_ = nullptr;
    QWidget* artboard_ = nullptr;
    class QLabel* artboardSize_ = nullptr;
    class QCheckBox* artboardTransparent_ = nullptr;
    QCheckBox* vectorFillOn_ = nullptr;
    QToolButton* vectorFill_ = nullptr;
    QCheckBox* vectorStrokeOn_ = nullptr;
    QToolButton* vectorStroke_ = nullptr;
    NumberControl* vectorWidth_ = nullptr;
    QComboBox* vectorAlign_ = nullptr;
    QComboBox* vectorCap_ = nullptr;
    QComboBox* vectorJoin_ = nullptr;
    QComboBox* vectorDash_ = nullptr;
    QWidget* vectorNodeGroup_ = nullptr;
    SegmentedControl* vectorNodeKind_ = nullptr;
    // The Type bar.
    QWidget* type_ = nullptr;
    FontPicker* typeFont_ = nullptr;
    std::optional<TextStyle> fontPreviewBase_; // The text as it was when the font list opened.
    NumberControl* typeSize_ = nullptr;
    QToolButton* typeColor_ = nullptr;
    SegmentedControl* typeAlignment_ = nullptr;
    NumberControl* typeTracking_ = nullptr;
    NumberControl* typeLeading_ = nullptr;
    QWidget* typeEditing_ = nullptr;
    QPushButton* typeEdit_ = nullptr;
    bool syncingType_ = false;
    class QCheckBox* sampleRing_ = nullptr;
    ChoiceControl* eyedropperSample_ = nullptr;
    QComboBox* cropRatio_ = nullptr;
    QLabel* cropSize_ = nullptr;
    QPushButton* cropCancel_ = nullptr;
    QPushButton* cropApply_ = nullptr;
    QString customRatio_ = QStringLiteral("4:5");
    // Move.
    QWidget* move_ = nullptr;
    QCheckBox* autoSelect_ = nullptr;
    QCheckBox* showControls_ = nullptr;
    QWidget* transformValues_ = nullptr;
    class ValueField* x_ = nullptr;
    class ValueField* y_ = nullptr;
    class ValueField* w_ = nullptr;
    class ValueField* h_ = nullptr;
    class ValueField* scale_ = nullptr;
    class ValueField* rotation_ = nullptr;
    QToolButton* lockRatio_ = nullptr;
    QComboBox* sampling_ = nullptr;
    QPushButton* align_ = nullptr;
    QWidget* transformPending_ = nullptr; // Cancel and Apply, for a distortion.
};

} // namespace pe
