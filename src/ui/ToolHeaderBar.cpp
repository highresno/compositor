#include "ui/ToolHeaderBar.h"
#include "document/Artboard.h"

#include "ui/FontPicker.h"

#include "document/CropMath.h"
#include "document/EditorSession.h"
#include "icons/IconProvider.h"
#include "theme/Theme.h"
#include "ui/Controls.h"

#include <QApplication>
#include <QGuiApplication>
#include <QCheckBox>
#include <QSettings>
#include <QComboBox>
#include <QFrame>
#include <QLineEdit>
#include <QVBoxLayout>
#include <QKeyEvent>
#include <QPushButton>
#include <QScrollArea>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPainterPathStroker>
#include <QStackedWidget>
#include <QToolButton>
#include <cmath>

namespace pe {

namespace {
int token(const char* key) { return int(Theme::size(QString::fromLatin1(key))); }
} // namespace

namespace {
// The Sample menu the sampling tools share: Current Layer, Current & Below, All Layers.
ChoiceControl* makeSampleControl(QWidget* parent, const QString& name, const QString& tip) {
    QStringList items;
    for (SampleLayers sample : allSampleLayers) items << sampleLayersName(sample);
    auto* control = new ChoiceControl(ToolHeaderBar::tr("Sample"), items, parent);
    control->setObjectName(name);
    control->setToolTip(tip);
    return control;
}
} // namespace

ToolHeaderBar::ToolHeaderBar(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("ToolHeaderBar"));
    setAttribute(Qt::WA_StyledBackground);
    auto* layout = new QHBoxLayout(this);
    const int padding = token("size.toolHeader.paddingX");
    layout->setContentsMargins(padding, 0, padding, 0);
    layout->setSpacing(token("size.toolHeader.spacing"));
    title_ = new QLabel(this);
    title_->setObjectName(QStringLiteral("ToolHeaderTitle"));
    layout->addWidget(title_);
    pages_ = new QStackedWidget(this);
    empty_ = new QWidget(pages_);
    pages_->addWidget(empty_);
    brush_ = makeBrushControls();
    pages_->addWidget(brush_);
    selection_ = makeSelectionControls();
    pages_->addWidget(selection_);
    crop_ = makeCropControls();
    pages_->addWidget(crop_);
    move_ = makeMoveControls();
    pages_->addWidget(move_);
    // The Eyedropper's one option.
    eyedropper_ = new QWidget(pages_);
    {
        auto* row = new QHBoxLayout(eyedropper_);
        row->setContentsMargins(0, 0, 0, 0);
        eyedropperSample_ = makeSampleControl(eyedropper_, QStringLiteral("EyedropperSample"),
                                              tr("Pick from the active layer only, from it and the layers below, or from the canvas as shown"));
        row->addWidget(eyedropperSample_, 0, Qt::AlignVCenter);
        connect(eyedropperSample_, &ChoiceControl::picked, this, [this](int index) {
            if (session_) session_->setEyedropperSample(SampleLayers(index));
        });
        sampleRing_ = new QCheckBox(tr("Sample Ring"), eyedropper_);
        sampleRing_->setObjectName(QStringLiteral("EyedropperSampleRing"));
        sampleRing_->setToolTip(tr("Show the sampled color over the previous one around the pointer while sampling."));
        row->addWidget(sampleRing_);
        row->addStretch(1);
        connect(sampleRing_, &QCheckBox::toggled, this, [this](bool on) {
            if (session_) session_->setShowsSampleRing(on);
        });
    }
    pages_->addWidget(eyedropper_);
    gradient_ = makeGradientControls();
    pages_->addWidget(gradient_);
    shape_ = makeShapeControls();
    pages_->addWidget(shape_);
    type_ = makeTypeControls();
    pages_->addWidget(type_);
    vector_ = makeVectorControls();
    pages_->addWidget(vector_);
    artboard_ = makeArtboardControls();
    pages_->addWidget(artboard_);
    layout->addWidget(pages_, 1);
    // The Mode picker shows Shift (add) and Alt (subtract) while they're held.
    qApp->installEventFilter(this);
    setTool(Tool::Idle);
}

bool ToolHeaderBar::eventFilter(QObject* watched, QEvent* event) {
    if ((event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease) && pages_->currentWidget() == selection_) {
        const int key = static_cast<QKeyEvent*>(event)->key();
        if (key == Qt::Key_Shift || key == Qt::Key_Alt) QMetaObject::invokeMethod(this, &ToolHeaderBar::syncSelection, Qt::QueuedConnection);
    }
    // Ctrl turns Auto Select the other way and Shift the ratio lock while held, and the bar shows them turned.
    if ((event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease) && pages_->currentWidget() == move_) {
        const int key = static_cast<QKeyEvent*>(event)->key();
        if (key == Qt::Key_Shift || key == Qt::Key_Control) QMetaObject::invokeMethod(this, &ToolHeaderBar::syncMove, Qt::QueuedConnection);
    }
    return QWidget::eventFilter(watched, event);
}

void ToolHeaderBar::setSession(EditorSession* session) {
    if (session_) disconnect(session_, nullptr, this, nullptr);
    session_ = session;
    if (session_) {
        connect(session_, &EditorSession::brushSettingsChanged, this, &ToolHeaderBar::syncBrush);
        connect(session_, &EditorSession::activeLayerChanged, this, &ToolHeaderBar::syncBrush);
        connect(session_, &EditorSession::documentChanged, this, &ToolHeaderBar::syncBrush);
        connect(session_, &EditorSession::documentChanged, this, &ToolHeaderBar::syncSelection);
        connect(session_, &EditorSession::selectionDraftChanged, this, &ToolHeaderBar::syncSelection);
        connect(session_, &EditorSession::cropChanged, this, &ToolHeaderBar::syncCrop);
        connect(session_, &EditorSession::documentChanged, this, &ToolHeaderBar::syncMove);
        connect(session_, &EditorSession::overlayChanged, this, &ToolHeaderBar::syncMove);
        connect(session_, &EditorSession::viewOptionsChanged, this, &ToolHeaderBar::syncMove);
        connect(session_, &EditorSession::activeLayerChanged, this, &ToolHeaderBar::syncMove);
        connect(session_, &EditorSession::documentChanged, this, &ToolHeaderBar::syncCrop);
        connect(session_, &EditorSession::gradientChanged, this, &ToolHeaderBar::syncGradient);
        connect(session_, &EditorSession::paletteChanged, this, &ToolHeaderBar::syncGradient);
        connect(session_, &EditorSession::activeLayerChanged, this, &ToolHeaderBar::syncGradient);
        connect(session_, &EditorSession::documentChanged, this, &ToolHeaderBar::syncGradient);
        connect(session_, &EditorSession::shapeChanged, this, &ToolHeaderBar::syncShape);
        connect(session_, &EditorSession::documentChanged, this, &ToolHeaderBar::syncShape);
        connect(session_, &EditorSession::activeLayerChanged, this, &ToolHeaderBar::syncShape);
        connect(session_, &EditorSession::paletteChanged, this, &ToolHeaderBar::syncShape);
        connect(session_, &EditorSession::colorPickerChanged, this, &ToolHeaderBar::syncShape);
        connect(session_, &EditorSession::vectorChanged, this, &ToolHeaderBar::syncVector);
        connect(session_, &EditorSession::documentChanged, this, &ToolHeaderBar::syncArtboard);
        connect(session_, &EditorSession::activeLayerChanged, this, &ToolHeaderBar::syncArtboard);
        connect(session_, &EditorSession::documentChanged, this, &ToolHeaderBar::syncVector);
        connect(session_, &EditorSession::activeLayerChanged, this, &ToolHeaderBar::syncVector);
        connect(session_, &EditorSession::colorPickerChanged, this, &ToolHeaderBar::syncVector);
        connect(session_, &EditorSession::textChanged, this, &ToolHeaderBar::syncType);
        connect(session_, &EditorSession::textDraftEdited, this, &ToolHeaderBar::syncType);
        connect(session_, &EditorSession::activeLayerChanged, this, &ToolHeaderBar::syncType);
        connect(session_, &EditorSession::documentChanged, this, &ToolHeaderBar::syncType);
        connect(session_, &EditorSession::colorPickerChanged, this, &ToolHeaderBar::syncType);
        connect(session_, &EditorSession::viewOptionsChanged, this, [this] {
            const QSignalBlocker block(sampleRing_);
            sampleRing_->setChecked(session_->showsSampleRing());
        });
        const QSignalBlocker block(sampleRing_);
        sampleRing_->setChecked(session_->showsSampleRing());
    }
    syncBrush();
    syncSelection();
    syncCrop();
    syncMove();
    syncGradient();
    syncShape();
    syncVector();
    syncType();
}

void ToolHeaderBar::setTool(Tool tool) {
    tool_ = tool;
    const bool selecting = tool == Tool::Marquee || tool == Tool::Lasso || tool == Tool::Wand;
    const bool brushTool = tool == Tool::Brush || tool == Tool::SpotHealing || tool == Tool::CloneStamp || tool == Tool::Blur;
    pages_->setCurrentWidget(brushTool ? brush_ : selecting ? selection_ : tool == Tool::Crop ? crop_
                                                                              : tool == Tool::Move ? move_
                                                                              : tool == Tool::Eyedropper ? eyedropper_
                                                                              : tool == Tool::Gradient   ? gradient_
                                                                              : tool == Tool::Shape      ? shape_
                                                                              : tool == Tool::Type       ? type_
                                                                              : tool == Tool::Artboard   ? artboard_
                                                                              : tool == Tool::Pen || tool == Tool::Node || tool == Tool::Pencil ? vector_ : empty_);
    syncArtboard();
    syncBrush();
    syncGradient();
    syncShape();
    syncVector();
    syncType();
    syncSelection();
    syncCrop();
    syncMove();
}

void ToolHeaderBar::setPenSeen(bool seen) {
    if (penSeen_ == seen) return;
    penSeen_ = seen;
    syncBrush();
}

QWidget* ToolHeaderBar::makeBrushControls() {
    auto* page = new QWidget(pages_);
    page->setObjectName(QStringLiteral("BrushControls"));
    auto* row = new QHBoxLayout(page);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(token("size.toolHeader.groupSpacing"));
    const auto settingsChange = [this](auto&& change) {
        if (!session_) return;
        BrushSettings settings = session_->brushSettings();
        change(settings);
        session_->setBrushSettings(settings);
    };

    brushMode_ = new SegmentedControl({tr("Paint"), tr("Erase")}, page);
    brushMode_->setToolTip(tr("Paint with the foreground color (B), or erase pixels away (E)"));
    connect(brushMode_, &SegmentedControl::picked, this, [this](int index) {
        if (session_) session_->setBrushErasing(index == 1);
    });
    row->addWidget(brushMode_, 0, Qt::AlignVCenter);

    blurMode_ = new SegmentedControl({tr("Liquify"), tr("Blur"), tr("Smudge")}, page);
    blurMode_->setObjectName(QStringLiteral("BlurMode"));
    blurMode_->setToolTip(tr("Liquify pushes pixels · Blur softens · Smudge drags color along (Tab switches)"));
    connect(blurMode_, &SegmentedControl::picked, this, [this](int index) {
        if (session_) session_->setBlurMode(BlurToolMode(index));
    });
    row->addWidget(blurMode_, 0, Qt::AlignVCenter);

    healMode_ = new SegmentedControl({tr("Content-Aware"), tr("Create Texture"), tr("Proximity Match")}, page);
    healMode_->setObjectName(QStringLiteral("SpotHealingType"));
    healMode_->setToolTip(tr("How the spot is rebuilt from what's around it (Tab switches)"));
    connect(healMode_, &SegmentedControl::picked, this, [this](int index) {
        if (session_) session_->setSpotHealingMode(SpotHealingMode(index));
    });
    row->addWidget(healMode_, 0, Qt::AlignVCenter);

    cloneAligned_ = new QCheckBox(tr("Aligned"), page);
    cloneAligned_->setObjectName(QStringLiteral("CloneAligned"));
    cloneAligned_->setToolTip(tr("Keep the source moving with the brush between strokes; off starts every stroke at the source point"));
    cloneAligned_->setFocusPolicy(Qt::NoFocus);
    connect(cloneAligned_, &QCheckBox::toggled, this, [this](bool on) {
        if (!session_) return;
        CloneSettings settings = session_->cloneSettings();
        settings.aligned = on;
        session_->setCloneSettings(settings);
    });
    row->addWidget(cloneAligned_);

    cloneSample_ = makeSampleControl(page, QStringLiteral("CloneSample"),
                                     tr("Copy from the active layer only, from it and the layers below, or from every visible layer as shown (Tab switches)"));
    connect(cloneSample_, &ChoiceControl::picked, this, [this](int index) {
        if (!session_) return;
        CloneSettings settings = session_->cloneSettings();
        settings.sample = SampleLayers(index);
        session_->setCloneSettings(settings);
    });
    row->addWidget(cloneSample_, 0, Qt::AlignVCenter);

    healSample_ = makeSampleControl(page, QStringLiteral("SpotHealingSample"),
                                    tr("Rebuild from the active layer only, from it and the layers below, or from every visible layer; "
                                       "the repair goes into the active layer, so it can be an empty one"));
    connect(healSample_, &ChoiceControl::picked, this, [this](int index) {
        if (session_) session_->setSpotHealingSample(SampleLayers(index));
    });
    row->addWidget(healSample_, 0, Qt::AlignVCenter);

    blurSample_ = makeSampleControl(page, QStringLiteral("BlurSample"),
                                    tr("Soften or smudge the active layer only, it and the layers below, or every visible layer; "
                                       "the result goes into the active layer"));
    connect(blurSample_, &ChoiceControl::picked, this, [this](int index) {
        if (session_) session_->setBlurSample(SampleLayers(index));
    });
    row->addWidget(blurSample_, 0, Qt::AlignVCenter);

    size_ = new NumberControl(tr("Size"), 1, 2000, false, QString(), page);
    size_->field()->setFixedWidth(token("size.toolHeader.sizeField"));
    size_->setFieldToolTip(tr("Brush size in pixels ([ and ] change it)"));
    connect(size_, &NumberControl::valueEdited, this, [settingsChange](int value) { settingsChange([&](BrushSettings& s) { s.diameter = value; }); });
    row->addWidget(size_);

    const auto pressureButton = [this, page](const QString& tip) {
        auto* button = new QToolButton(page);
        button->setObjectName(QStringLiteral("PressureButton"));
        button->setCheckable(true);
        button->setIcon(Icons::get(Icon::PenPressure));
        button->setToolTip(tip);
        button->setFocusPolicy(Qt::NoFocus);
        return button;
    };
    pressureSize_ = pressureButton(tr("Pen pressure sets the size: a light touch paints a thinner line"));
    connect(pressureSize_, &QToolButton::toggled, this,
            [settingsChange](bool on) { settingsChange([&](BrushSettings& s) { s.pressureSize = on; }); });
    row->addWidget(pressureSize_);

    hardness_ = new NumberControl(tr("Hardness"), 0, 100, true, QStringLiteral("%"), page);
    hardness_->setFieldToolTip(tr("Hardness ({ and } change it)"));
    connect(hardness_, &NumberControl::valueEdited, this,
            [settingsChange](int value) { settingsChange([&](BrushSettings& s) { s.hardness = value / 100.0; }); });
    row->addWidget(hardness_);

    opacity_ = new NumberControl(tr("Opacity"), 1, 100, true, QStringLiteral("%"), page);
    opacity_->setFieldToolTip(tr("Press 1–9 for 10–90%, 0 for 100%"));
    connect(opacity_, &NumberControl::valueEdited, this,
            [settingsChange](int value) { settingsChange([&](BrushSettings& s) { s.opacity = value / 100.0; }); });
    row->addWidget(opacity_);

    pressureOpacity_ = pressureButton(tr("Pen pressure sets the opacity: a light touch paints fainter, up to the brush’s Opacity"));
    connect(pressureOpacity_, &QToolButton::toggled, this,
            [settingsChange](bool on) { settingsChange([&](BrushSettings& s) { s.pressureOpacity = on; }); });
    row->addWidget(pressureOpacity_);

    // Blur softens by a radius of its own, apart from how strongly it lays the softening down. The slider covers
    // everyday radii; typing or scrubbing reaches up to 50.
    blurRadius_ = new NumberControl(tr("Radius"), 1, 50, true, QString(), page);
    blurRadius_->setObjectName(QStringLiteral("BlurRadius"));
    blurRadius_->setSliderMaximum(20);
    blurRadius_->setFieldToolTip(tr("How far the blur softens, in pixels"));
    connect(blurRadius_, &NumberControl::valueEdited, this, [this](int value) {
        if (session_) session_->setBlurRadius(value);
    });
    row->addWidget(blurRadius_);

    smoothing_ = new NumberControl(tr("Smoothing"), 0, 100, true, QString(), page);
    smoothing_->setFieldToolTip(tr("The brush trails the pointer on a string this long, so a shaky hand still draws a smooth line"));
    connect(smoothing_, &NumberControl::valueEdited, this,
            [settingsChange](int value) { settingsChange([&](BrushSettings& s) { s.smoothing = value; }); });
    row->addWidget(smoothing_);

    antialias_ = new QCheckBox(tr("Anti-alias"), page);
    antialias_->setToolTip(tr("Smooth edges; turn off for hard pixel edges, like a pencil"));
    antialias_->setFocusPolicy(Qt::NoFocus);
    connect(antialias_, &QCheckBox::toggled, this,
            [settingsChange](bool on) { settingsChange([&](BrushSettings& s) { s.antialiased = on; }); });
    row->addWidget(antialias_);
    row->addStretch(1);
    // Painting a mask, the bar says so.
    maskNote_ = new QLabel(tr("Mask"), page);
    maskNote_->setObjectName(QStringLiteral("ToolHeaderNote"));
    row->addWidget(maskNote_);
    return page;
}

// The Marquee's and Lasso's bar (LassoControls.swift): shape, mode, Anti-alias, and Expand / Contract / Feather by an
// amount; with a selection, Deselect on the right.
QWidget* ToolHeaderBar::makeSelectionControls() {
    auto* page = new QWidget(pages_);
    page->setObjectName(QStringLiteral("SelectionControls"));
    auto* row = new QHBoxLayout(page);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(token("size.toolHeader.groupSpacing"));

    marqueeShape_ = new SegmentedControl({tr("Rectangle"), tr("Ellipse")}, page);
    marqueeShape_->setToolTip(tr("Press M to switch between Rectangle and Ellipse"));
    connect(marqueeShape_, &SegmentedControl::picked, this, [this](int index) {
        if (!session_) return;
        session_->cancelLasso();
        session_->marqueeKind = index == 1 ? OutlineKind::Ellipse : OutlineKind::Rectangle;
        syncSelection();
        emit selectionShapesChanged();
    });
    row->addWidget(marqueeShape_, 0, Qt::AlignVCenter);

    lassoShape_ = new SegmentedControl({tr("Freehand"), tr("Polygonal")}, page);
    lassoShape_->setToolTip(tr("Press L to switch between Freehand and Polygonal"));
    connect(lassoShape_, &SegmentedControl::picked, this, [this](int index) {
        if (!session_) return;
        session_->cancelLasso();
        session_->lassoKind = index == 1 ? OutlineKind::Polygonal : OutlineKind::Freehand;
        syncSelection();
        emit selectionShapesChanged();
    });
    row->addWidget(lassoShape_, 0, Qt::AlignVCenter);

    wandMode_ = new SegmentedControl({wandModeName(WandMode::Wand), wandModeName(WandMode::Object)}, page);
    wandMode_->setObjectName(QStringLiteral("WandMode"));
    wandMode_->setToolTip(tr("Press Tab to switch between Wand and Object"));
    connect(wandMode_, &SegmentedControl::picked, this, [this](int index) {
        if (!session_) return;
        session_->setWandMode(index == 1 ? WandMode::Object : WandMode::Wand);
        syncSelection();
        emit selectionShapesChanged();
    });
    row->addWidget(wandMode_, 0, Qt::AlignVCenter);

    selectionMode_ = new SegmentedControl({tr("New"), tr("Add"), tr("Subtract")}, page);
    selectionMode_->setToolTip(tr("Hold Shift to add or Alt to subtract for one outline"));
    connect(selectionMode_, &SegmentedControl::picked, this, [this](int index) {
        if (!session_) return;
        session_->selectionModeChoice = index == 1 ? SelectionMode::Add : index == 2 ? SelectionMode::Subtract : SelectionMode::Replace;
        syncSelection();
    });
    row->addWidget(selectionMode_, 0, Qt::AlignVCenter);

    // Wand: Tolerance, Sample Size, which pixels to read, and whether matches must connect.
    wandGroup_ = new QWidget(page);
    {
        auto* wand = new QHBoxLayout(wandGroup_);
        wand->setContentsMargins(0, 0, 0, 0);
        wand->setSpacing(token("size.toolHeader.groupSpacing"));
        wandTolerance_ = new NumberControl(tr("Tolerance"), 0, 255, false, QString(), wandGroup_);
        wandTolerance_->setObjectName(QStringLiteral("WandTolerance"));
        wandTolerance_->setToolTip(tr("How far each color channel (0–255) can differ from the clicked color and still be selected"));
        connect(wandTolerance_, &NumberControl::valueEdited, this, [this](int value) {
            if (session_) session_->wandSettings.tolerance = value;
        });
        wand->addWidget(wandTolerance_);
        wandSampleSize_ = new QComboBox(wandGroup_);
        wandSampleSize_->setObjectName(QStringLiteral("WandSampleSize"));
        for (WandSampleSize size : {WandSampleSize::Point, WandSampleSize::ThreeByThree, WandSampleSize::FiveByFive})
            wandSampleSize_->addItem(wandSampleSizeName(size));
        wandSampleSize_->setToolTip(tr("Match the clicked pixel, or the average of the pixels around it"));
        wandSampleSize_->setFocusPolicy(Qt::NoFocus);
        connect(wandSampleSize_, &QComboBox::activated, this, [this](int index) {
            if (session_) session_->wandSettings.sampleSize = WandSampleSize(index);
        });
        wand->addWidget(wandSampleSize_, 0, Qt::AlignVCenter);
        wandSample_ = makeSampleControl(wandGroup_, QStringLiteral("WandSample"),
                                        tr("Read colors from the active layer only, from it and the layers below, or from every visible layer as shown"));
        connect(wandSample_, &ChoiceControl::picked, this, [this](int index) {
            if (session_) session_->wandSettings.sample = SampleLayers(index);
        });
        wand->addWidget(wandSample_, 0, Qt::AlignVCenter);
        wandContiguous_ = new QCheckBox(tr("Contiguous"), wandGroup_);
        wandContiguous_->setObjectName(QStringLiteral("WandContiguous"));
        wandContiguous_->setToolTip(tr("Select only similar pixels connected to the one you click; off selects them everywhere"));
        wandContiguous_->setFocusPolicy(Qt::NoFocus);
        connect(wandContiguous_, &QCheckBox::toggled, this, [this](bool on) {
            if (session_) session_->wandSettings.contiguous = on;
        });
        wand->addWidget(wandContiguous_);
    }
    row->addWidget(wandGroup_);
    // Object: which pixels to analyze, and how far to move the found edge.
    objectGroup_ = new QWidget(page);
    {
        auto* object = new QHBoxLayout(objectGroup_);
        object->setContentsMargins(0, 0, 0, 0);
        object->setSpacing(token("size.toolHeader.groupSpacing"));
        objectSample_ = makeSampleControl(objectGroup_, QStringLiteral("ObjectSample"),
                                          tr("Analyze the active layer only, it and the layers below, or every visible layer as shown"));
        connect(objectSample_, &ChoiceControl::picked, this, [this](int index) {
            if (session_) session_->objectSelectionSettings.sample = SampleLayers(index);
        });
        object->addWidget(objectSample_, 0, Qt::AlignVCenter);
        objectEdge_ = new NumberControl(tr("Edge"), -10, 10, false, QString(), objectGroup_);
        objectEdge_->setObjectName(QStringLiteral("ObjectEdge"));
        objectEdge_->setToolTip(tr("Positive values tighten the detected mask inward; negative values expand it outward"));
        connect(objectEdge_, &NumberControl::valueEdited, this, [this](int value) {
            if (session_) session_->objectSelectionSettings.edgeOffset = value;
        });
        object->addWidget(objectEdge_);
    }
    row->addWidget(objectGroup_);

    selectionAntialias_ = new QCheckBox(tr("Anti-alias"), page);
    selectionAntialias_->setToolTip(tr("Smooth selection edges; turn off for hard pixel edges"));
    selectionAntialias_->setFocusPolicy(Qt::NoFocus);
    connect(selectionAntialias_, &QCheckBox::toggled, this, [this](bool on) {
        if (session_) session_->selectionAntialiased = on;
    });
    row->addWidget(selectionAntialias_);

    auto* divider = new QWidget(page);
    divider->setObjectName(QStringLiteral("ToolHeaderDivider"));
    divider->setAttribute(Qt::WA_StyledBackground);
    row->addWidget(divider, 0, Qt::AlignVCenter);

    // Expand, Contract and Feather share one amount (1–500, 5 at first); all off without a selection.
    modifyGroup_ = new QWidget(page);
    modifyGroup_->setToolTip(tr("How many pixels to expand, contract or feather the selection by"));
    auto* modify = new QHBoxLayout(modifyGroup_);
    modify->setContentsMargins(0, 0, 0, 0);
    modify->setSpacing(token("size.toolHeader.controlSpacing"));
    modifyAmount_ = new NumberControl(tr("Size"), 1, 500, false, QString(), modifyGroup_);
    modifyAmount_->setFieldToolTip(tr("How many pixels to expand, contract or feather the selection by"));
    connect(modifyAmount_, &NumberControl::valueEdited, this, [this](int value) {
        if (session_) session_->selectionModifyAmount = value;
    });
    modify->addWidget(modifyAmount_);
    auto* pill = new QWidget(modifyGroup_);
    pill->setObjectName(QStringLiteral("SelectionModifyPill"));
    pill->setAttribute(Qt::WA_StyledBackground);
    auto* pillRow = new QHBoxLayout(pill);
    pillRow->setContentsMargins(0, 0, 0, 0);
    pillRow->setSpacing(0);
    const auto modifyButton = [&](Icon icon, const QString& name, auto apply) {
        auto* button = new QToolButton(pill);
        button->setObjectName(QStringLiteral("SelectionModifyButton"));
        button->setIcon(Icons::get(icon));
        connect(&Theme::instance(), &Theme::changed, button, [button, icon] { button->setIcon(Icons::get(icon)); });
        button->setToolTip(tr("%1 the selection by this many pixels").arg(name));
        button->setAccessibleName(name);
        button->setFocusPolicy(Qt::NoFocus);
        connect(button, &QToolButton::clicked, this, [this, apply] {
            if (session_) apply(session_.data(), session_->selectionModifyAmount);
        });
        pillRow->addWidget(button);
    };
    modifyButton(Icon::SelectionExpand, tr("Expand"), [](EditorSession* s, int amount) { s->expandSelection(amount); });
    modifyButton(Icon::SelectionContract, tr("Contract"), [](EditorSession* s, int amount) { s->contractSelection(amount); });
    modifyButton(Icon::SelectionFeather, tr("Feather"), [](EditorSession* s, int amount) { s->featherSelection(std::min(250, amount)); });
    modify->addWidget(pill, 0, Qt::AlignVCenter);
    row->addWidget(modifyGroup_);
    row->addStretch(1);

    emptyNote_ = new QLabel(tr("Empty selection"), page);
    emptyNote_->setObjectName(QStringLiteral("ToolHeaderNote"));
    row->addWidget(emptyNote_);
    auto* deselect = new QPushButton(tr("Deselect"), page);
    deselect->setObjectName(QStringLiteral("ToolHeaderButton"));
    deselect->setFocusPolicy(Qt::NoFocus);
    connect(deselect, &QPushButton::clicked, this, [this] {
        if (session_) session_->deselect();
    });
    row->addWidget(deselect, 0, Qt::AlignVCenter);
    deselect_ = deselect;
    return page;
}

void ToolHeaderBar::syncSelection() {
    if (!selection_) return;
    const bool marquee = tool_ == Tool::Marquee;
    marqueeShape_->setVisible(marquee);
    lassoShape_->setVisible(tool_ == Tool::Lasso);
    const bool magic = tool_ == Tool::Wand;
    wandMode_->setVisible(magic);
    if (!session_) {
        wandGroup_->setVisible(false);
        objectGroup_->setVisible(false);
        return;
    }
    const bool object = session_->wandMode() == WandMode::Object;
    wandMode_->setCurrent(object ? 1 : 0);
    wandGroup_->setVisible(magic && !object);
    objectGroup_->setVisible(magic && object);
    wandTolerance_->setValue(session_->wandSettings.tolerance);
    wandSampleSize_->setCurrentIndex(int(session_->wandSettings.sampleSize));
    wandSample_->setCurrent(int(session_->wandSettings.sample));
    {
        const QSignalBlocker block(wandContiguous_);
        wandContiguous_->setChecked(session_->wandSettings.contiguous);
    }
    objectSample_->setCurrent(int(session_->objectSelectionSettings.sample));
    objectEdge_->setValue(session_->objectSelectionSettings.edgeOffset);
    selectionAntialias_->setToolTip(magic && object ? tr("Smooth the detected object outline; turn off for the raw pixel mask")
                                                    : tr("Smooth selection edges; turn off for hard pixel edges"));
    marqueeShape_->setCurrent(session_->marqueeKind == OutlineKind::Ellipse ? 1 : 0);
    lassoShape_->setCurrent(session_->lassoKind == OutlineKind::Polygonal ? 1 : 0);
    // Held Shift or Alt, or an outline's own mode, shows live; a click sets the choice.
    const Qt::KeyboardModifiers held = QGuiApplication::queryKeyboardModifiers();
    const SelectionMode mode = session_->displayedSelectionMode(held & Qt::ShiftModifier, held & Qt::AltModifier);
    selectionMode_->setCurrent(mode == SelectionMode::Add ? 1 : mode == SelectionMode::Subtract ? 2 : 0);
    // Rectangles snap to whole pixels, so smoothing doesn't apply; ellipses and lassos curve.
    selectionAntialias_->setVisible(!marquee || session_->marqueeKind == OutlineKind::Ellipse);
    const QSignalBlocker blocker(selectionAntialias_);
    selectionAntialias_->setChecked(session_->selectionAntialiased);
    modifyAmount_->setValue(session_->selectionModifyAmount);
    modifyGroup_->setEnabled(session_->canModifySelection());
    const auto& selection = session_->selection();
    emptyNote_->setVisible(selection && selection->isEmpty());
    deselect_->setVisible(selection.has_value());
    deselect_->setEnabled(session_->canEditSelection());
    selection_->setEnabled(session_->document().has_value());
}

namespace {
// Grouped by shape: free and the canvas's own proportions, square, wide, tall.
const QList<QStringList>& ratioGroups() {
    static const QList<QStringList> groups{{QStringLiteral("Free"), QStringLiteral("Canvas")},
                                           {QStringLiteral("1:1")},
                                           {QStringLiteral("4:3"), QStringLiteral("16:9"), QStringLiteral("2.39:1")},
                                           {QStringLiteral("3:4"), QStringLiteral("9:16")}};
    return groups;
}
const QString customItem = QStringLiteral("Custom");
} // namespace

// The Crop tool's bar (CropControls.swift): the ratio, the frame's size, Cancel and Apply Crop.
QWidget* ToolHeaderBar::makeCropControls() {
    auto* page = new QWidget(pages_);
    page->setObjectName(QStringLiteral("CropControls"));
    auto* row = new QHBoxLayout(page);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(token("size.toolHeader.groupSpacing"));

    cropRatio_ = new QComboBox(page);
    cropRatio_->setObjectName(QStringLiteral("CropRatio"));
    cropRatio_->setFocusPolicy(Qt::NoFocus);
    cropRatio_->setFixedWidth(token("size.crop.ratioWidth"));
    cropRatio_->setToolTip(tr("Ratio"));
    connect(cropRatio_, &QComboBox::activated, this, [this](int index) {
        if (!session_) return;
        const QString choice = cropRatio_->itemData(index).toString();
        if (choice == customItem) {
            syncCrop(); // The menu goes back to the ratio in use until one is applied.
            showCustomRatio();
            return;
        }
        session_->setCropRatioChoice(choice);
    });
    row->addWidget(cropRatio_, 0, Qt::AlignVCenter);

    cropSize_ = new QLabel(page);
    cropSize_->setObjectName(QStringLiteral("CropSize"));
    row->addWidget(cropSize_);
    row->addStretch(1);

    cropCancel_ = new QPushButton(tr("Cancel"), page);
    cropCancel_->setObjectName(QStringLiteral("ToolHeaderButton"));
    cropCancel_->setFocusPolicy(Qt::NoFocus);
    connect(cropCancel_, &QPushButton::clicked, this, [this] {
        if (session_) session_->cancelCrop();
    });
    row->addWidget(cropCancel_, 0, Qt::AlignVCenter);
    cropApply_ = new QPushButton(tr("Apply Crop"), page);
    cropApply_->setObjectName(QStringLiteral("ToolHeaderButton"));
    cropApply_->setFocusPolicy(Qt::NoFocus);
    connect(cropApply_, &QPushButton::clicked, this, [this] {
        if (session_) session_->commitCrop();
    });
    row->addWidget(cropApply_, 0, Qt::AlignVCenter);
    return page;
}

void ToolHeaderBar::syncCrop() {
    if (!crop_ || !session_) return;
    const QString choice = session_->cropRatioChoice();
    {
        const QSignalBlocker blocker(cropRatio_);
        cropRatio_->clear();
        bool known = false;
        for (qsizetype group = 0; group < ratioGroups().size(); ++group) {
            if (group > 0) cropRatio_->insertSeparator(cropRatio_->count());
            for (const QString& ratio : ratioGroups()[group]) {
                cropRatio_->addItem(ratio == QLatin1String("Free") ? tr("Free") : ratio == QLatin1String("Canvas") ? tr("Canvas") : ratio, ratio);
                known = known || ratio == choice;
            }
        }
        if (!known) cropRatio_->addItem(choice, choice);
        cropRatio_->insertSeparator(cropRatio_->count());
        cropRatio_->addItem(tr("Custom…"), customItem);
        cropRatio_->setCurrentIndex(cropRatio_->findData(choice));
    }
    const auto& rect = session_->cropRect();
    cropSize_->setVisible(rect.has_value());
    if (rect) cropSize_->setText(tr("%1 × %2 px").arg(int(rect->width())).arg(int(rect->height())));
    cropCancel_->setEnabled(rect.has_value());
    cropApply_->setEnabled(rect.has_value());
    crop_->setEnabled(session_->document().has_value());
}

// A small popup under the ratio menu: width:height, checked as it's typed.
void ToolHeaderBar::showCustomRatio() {
    auto* popup = new QFrame(this, Qt::Popup);
    popup->setObjectName(QStringLiteral("CustomRatioPopup"));
    popup->setAttribute(Qt::WA_DeleteOnClose);
    popup->setAttribute(Qt::WA_StyledBackground);
    auto* column = new QVBoxLayout(popup);
    const int padding = token("size.customRatio.padding");
    column->setContentsMargins(padding, padding, padding, padding);
    column->setSpacing(token("size.customRatio.spacing"));
    auto* title = new QLabel(tr("Custom ratio"), popup);
    title->setObjectName(QStringLiteral("CustomRatioTitle"));
    column->addWidget(title);
    auto* field = new QLineEdit(customRatio_, popup);
    field->setObjectName(QStringLiteral("CustomRatioField"));
    field->setPlaceholderText(tr("Width:Height"));
    column->addWidget(field);
    auto* caption = new QLabel(tr("Width:height, such as 4:5 or 3:2"), popup);
    caption->setObjectName(QStringLiteral("ToolHeaderNote"));
    column->addWidget(caption);
    auto* warning = new QLabel(tr("Enter a positive ratio within the document size limits."), popup);
    warning->setObjectName(QStringLiteral("Warning"));
    warning->setWordWrap(true);
    column->addWidget(warning);
    auto* buttons = new QHBoxLayout;
    auto* cancel = new QPushButton(tr("Cancel"), popup);
    auto* apply = new QPushButton(tr("Apply"), popup);
    apply->setObjectName(QStringLiteral("PrimaryButton"));
    apply->setDefault(true);
    buttons->addWidget(cancel);
    buttons->addStretch(1);
    buttons->addWidget(apply);
    column->addLayout(buttons);
    const auto check = [field, warning, apply] {
        const bool ok = CropMath::ratio(field->text()).has_value();
        warning->setVisible(!ok);
        apply->setEnabled(ok);
    };
    check();
    connect(field, &QLineEdit::textChanged, popup, check);
    const auto applyRatio = [this, field, popup] {
        if (!CropMath::ratio(field->text()) || !session_) return;
        QStringList parts = field->text().split(QLatin1Char(':'));
        for (QString& part : parts) part = part.trimmed().replace(QLatin1Char(','), QLatin1Char('.'));
        customRatio_ = parts.join(QLatin1Char(':'));
        session_->setCropRatioChoice(customRatio_);
        popup->close();
    };
    connect(field, &QLineEdit::returnPressed, popup, applyRatio);
    connect(apply, &QPushButton::clicked, popup, applyRatio);
    connect(cancel, &QPushButton::clicked, popup, &QWidget::close);
    popup->setFixedWidth(token("size.customRatio.width"));
    popup->adjustSize();
    popup->move(cropRatio_->mapToGlobal(QPoint(0, cropRatio_->height() + token("size.customRatio.gap"))));
    popup->show();
    field->setFocus();
    field->selectAll();
}

// The Move tool's bar (TransformInspector.swift): Auto Select, the box's position, size, scale and angle as numbers,
// sampling, flips, and Align. Typed values show on the canvas at once and apply as one step when the field lets go.
QWidget* ToolHeaderBar::makeMoveControls() {
    auto* page = new QWidget(pages_);
    page->setObjectName(QStringLiteral("MoveControls"));
    auto* row = new QHBoxLayout(page);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(token("size.toolHeader.groupSpacing"));
    autoSelect_ = new QCheckBox(tr("Auto Select"), page);
    autoSelect_->setFocusPolicy(Qt::NoFocus);
    autoSelect_->setToolTip(tr("Select layers by clicking the canvas. Hold Ctrl to turn it the other way while you click."));
    connect(autoSelect_, &QCheckBox::toggled, this, [this](bool on) {
        if (!session_) return;
        const bool ctrl = QGuiApplication::queryKeyboardModifiers() & Qt::ControlModifier;
        session_->transformAutoSelect = on != ctrl;
        // The person's, like View's options: every project and the next launch take it.
        QSettings().setValue(QStringLiteral("view/autoSelect"), session_->transformAutoSelect);
    });
    row->addWidget(autoSelect_);
    showControls_ = new QCheckBox(tr("Show Controls"), page);
    showControls_->setFocusPolicy(Qt::NoFocus);
    showControls_->setToolTip(tr("Show the transform box and handles (Ctrl+H). When hidden, drag anywhere to move the layer."));
    connect(showControls_, &QCheckBox::toggled, this, [this](bool on) {
        if (session_) session_->setViewOption(EditorSession::ViewOption::TransformControls, on);
    });
    row->addWidget(showControls_);

    // The numbers and Align scroll sideways when the window is too narrow for them, rather than squeezing.
    auto* scroll = new QScrollArea(page);
    scroll->setObjectName(QStringLiteral("ToolHeaderScroll"));
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setWidgetResizable(true);
    auto* strip = new QWidget(scroll);
    strip->setObjectName(QStringLiteral("ToolHeaderStrip"));
    auto* stripRow = new QHBoxLayout(strip);
    stripRow->setContentsMargins(0, 0, 0, 0);
    stripRow->setSpacing(token("size.toolHeader.groupSpacing"));
    transformValues_ = new QWidget(strip);
    auto* values = new QHBoxLayout(transformValues_);
    values->setContentsMargins(0, 0, 0, 0);
    values->setSpacing(token("size.toolHeader.groupSpacing"));
    const int longField = token("size.transformField.long");
    const auto addField = [&](ValueField*& field, const QString& title, double minimum, double maximum, const QString& suffix, int width,
                              std::function<void(LayerTransform&, double)> set) {
        field = new ValueField(title, minimum, maximum, suffix, width, transformValues_);
        connect(field, &ValueField::changed, this, [this, set](double value) {
            if (session_) session_->changeTransformFromFields([&](LayerTransform& t) { set(t, value); });
        });
        connect(field, &ValueField::finished, this, [this] {
            if (session_) session_->finishTransformFields();
        });
        values->addWidget(field);
    };
    addField(x_, QStringLiteral("X"), -30000, 30000, {}, longField, [](LayerTransform& t, double v) { t.origin.setX(v); });
    addField(y_, QStringLiteral("Y"), -30000, 30000, {}, longField, [](LayerTransform& t, double v) { t.origin.setY(v); });
    const auto resize = [this](LayerTransform& t, double v, bool width) {
        if (v < 1) return;
        const bool lock = session_->locksTransformRatio;
        if (width) {
            if (lock) t.size.setHeight(t.size.height() * v / t.size.width());
            t.size.setWidth(v);
        } else {
            if (lock) t.size.setWidth(t.size.width() * v / t.size.height());
            t.size.setHeight(v);
        }
    };
    addField(w_, QStringLiteral("W"), 1, 30000, {}, longField, [resize](LayerTransform& t, double v) { resize(t, v, true); });
    addField(h_, QStringLiteral("H"), 1, 30000, {}, longField, [resize](LayerTransform& t, double v) { resize(t, v, false); });
    lockRatio_ = new QToolButton(transformValues_);
    lockRatio_->setObjectName(QStringLiteral("PressureButton"));
    lockRatio_->setCheckable(true);
    lockRatio_->setIcon(Icons::get(Icon::Link));
    connect(&Theme::instance(), &Theme::changed, lockRatio_, [this] { lockRatio_->setIcon(Icons::get(Icon::Link)); });
    lockRatio_->setFocusPolicy(Qt::NoFocus);
    lockRatio_->setToolTip(tr("Lock aspect ratio. Hold Shift while dragging a handle to turn it the other way."));
    lockRatio_->setAccessibleName(tr("Lock aspect ratio"));
    connect(lockRatio_, &QToolButton::toggled, this, [this](bool on) {
        if (!session_) return;
        const bool shift = QGuiApplication::queryKeyboardModifiers() & Qt::ShiftModifier;
        session_->locksTransformRatio = on != shift;
    });
    values->addWidget(lockRatio_);
    addField(scale_, tr("Scale"), 0.1, 30000, QStringLiteral("%"), token("size.transformField.scale"), [this](LayerTransform& t, double v) {
        const auto pixels = session_->transformPixelSize();
        if (v <= 0 || !pixels) return;
        const QPointF center = t.center();
        t.size = QSizeF(pixels->width() * v / 100, pixels->height() * v / 100);
        t.origin = center - QPointF(t.size.width() / 2, t.size.height() / 2);
    });
    scale_->setToolTip(tr("Scale width and height together, about the center"));
    addField(rotation_, QStringLiteral("°"), -360, 360, {}, token("size.transformField.short"),
             [](LayerTransform& t, double v) { t.rotation = std::fmod(v, 360.0); });
    sampling_ = new QComboBox(transformValues_);
    sampling_->setObjectName(QStringLiteral("TransformSampling"));
    sampling_->setFocusPolicy(Qt::NoFocus);
    sampling_->setFixedWidth(token("size.transformSampling.width"));
    for (Sampling sampling : {Sampling::Nearest, Sampling::Smooth, Sampling::High}) sampling_->addItem(samplingName(sampling), int(sampling));
    connect(sampling_, &QComboBox::activated, this, [this](int index) {
        if (!session_) return;
        const Sampling sampling = Sampling(sampling_->itemData(index).toInt());
        session_->changeTransformFromFields([&](LayerTransform& t) { t.sampling = sampling; });
        session_->finishTransformFields();
    });
    values->addWidget(sampling_);
    auto* flips = new QWidget(transformValues_);
    flips->setObjectName(QStringLiteral("SelectionModifyPill"));
    flips->setAttribute(Qt::WA_StyledBackground);
    auto* flipRow = new QHBoxLayout(flips);
    flipRow->setContentsMargins(0, 0, 0, 0);
    flipRow->setSpacing(0);
    for (const bool horizontal : {true, false}) {
        auto* button = new QToolButton(flips);
        button->setObjectName(QStringLiteral("SelectionModifyButton"));
        const Icon icon = horizontal ? Icon::FlipHorizontal : Icon::FlipVertical;
        button->setIcon(Icons::get(icon));
        connect(&Theme::instance(), &Theme::changed, button, [button, icon] { button->setIcon(Icons::get(icon)); });
        const QString name = horizontal ? tr("Flip Horizontal") : tr("Flip Vertical");
        button->setToolTip(name);
        button->setAccessibleName(name);
        button->setFocusPolicy(Qt::NoFocus);
        connect(button, &QToolButton::clicked, this, [this, horizontal] {
            if (!session_) return;
            session_->changeTransformFromFields([&](LayerTransform& t) { (horizontal ? t.flipX : t.flipY) = !(horizontal ? t.flipX : t.flipY); });
            session_->finishTransformFields();
        });
        flipRow->addWidget(button);
    }
    values->addWidget(flips, 0, Qt::AlignVCenter);
    stripRow->addWidget(transformValues_);

    auto* divider = new QWidget(strip);
    divider->setObjectName(QStringLiteral("ToolHeaderDivider"));
    divider->setAttribute(Qt::WA_StyledBackground);
    stripRow->addWidget(divider, 0, Qt::AlignVCenter);
    align_ = new QPushButton(tr("Align"), strip);
    align_->setObjectName(QStringLiteral("ToolHeaderButton"));
    align_->setFocusPolicy(Qt::NoFocus);
    align_->setToolTip(tr("Line layers up with each other, the selection, or the canvas when one is selected"));
    connect(align_, &QPushButton::clicked, this, &ToolHeaderBar::showAlignPopup);
    stripRow->addWidget(align_, 0, Qt::AlignVCenter);
    stripRow->addStretch(1);
    scroll->setWidget(strip);
    row->addWidget(scroll, 1);
    // Only an edit that waits for them (a distortion) has anything to cancel or apply.
    transformPending_ = new QWidget(page);
    auto* pending = new QHBoxLayout(transformPending_);
    pending->setContentsMargins(0, 0, 0, 0);
    pending->setSpacing(token("size.toolHeader.groupSpacing"));
    for (const bool apply : {false, true}) {
        auto* button = new QPushButton(apply ? tr("Apply") : tr("Cancel"), transformPending_);
        button->setObjectName(QStringLiteral("ToolHeaderButton"));
        button->setFocusPolicy(Qt::NoFocus);
        connect(button, &QPushButton::clicked, this, [this, apply] {
            if (!session_) return;
            if (apply) session_->commitTransform();
            else session_->cancelTransform();
        });
        pending->addWidget(button);
    }
    row->addWidget(transformPending_, 0, Qt::AlignVCenter);
    return page;
}

void ToolHeaderBar::syncMove() {
    if (!move_ || !session_) return;
    const Qt::KeyboardModifiers held = QGuiApplication::queryKeyboardModifiers();
    {
        const QSignalBlocker a(autoSelect_), b(lockRatio_), c(sampling_), d(showControls_);
        showControls_->setChecked(session_->viewOption(EditorSession::ViewOption::TransformControls));
        autoSelect_->setChecked(session_->transformAutoSelect != bool(held & Qt::ControlModifier));
        lockRatio_->setChecked(session_->locksTransformRatio != bool(held & Qt::ShiftModifier));
    }
    const auto value = session_->editedTransform();
    const auto& edit = session_->transformEdit();
    // Numbers describe an ordinary transform; while distorted, the handles are the controls.
    transformValues_->setEnabled(value.has_value() && !(edit && edit->corners));
    transformPending_->setVisible(edit && edit->persistent);
    align_->setEnabled(session_->canAlignLayers());
    move_->setEnabled(session_->document().has_value());
    if (!value) return;
    x_->setValue(value->origin.x());
    y_->setValue(value->origin.y());
    w_->setValue(value->size.width());
    h_->setValue(value->size.height());
    const auto pixels = session_->transformPixelSize();
    scale_->setValue(value->size.width() / std::max(1.0, pixels ? pixels->width() : value->size.width()) * 100);
    rotation_->setValue(value->rotation);
    const QSignalBlocker blocker(sampling_);
    sampling_->setCurrentIndex(sampling_->findData(int(value->sampling)));
}

// Horizontal on the top row, vertical below: align three ways, then distribute two (three or more layers).
void ToolHeaderBar::showAlignPopup() {
    if (!session_) return;
    auto* popup = new QFrame(this, Qt::Popup);
    popup->setObjectName(QStringLiteral("AlignPopup"));
    popup->setAttribute(Qt::WA_DeleteOnClose);
    popup->setAttribute(Qt::WA_StyledBackground);
    auto* column = new QVBoxLayout(popup);
    const int padding = token("size.alignPopup.padding");
    column->setContentsMargins(padding, padding, padding, padding);
    column->setSpacing(token("size.alignPopup.spacing"));
    struct Entry {
        Icon icon;
        QString title;
        std::function<void(EditorSession*)> run;
        bool distribute;
    };
    const auto alignEntry = [](Icon icon, LayerAlignment alignment) {
        return Entry{icon, tr("Align %1").arg(alignmentName(alignment)), [alignment](EditorSession* s) { s->alignLayers(alignment); }, false};
    };
    const auto distributeEntry = [](Icon icon, LayerDistribution distribution) {
        return Entry{icon, tr("Distribute %1 (three or more layers)").arg(distributionName(distribution)),
                     [distribution](EditorSession* s) { s->distributeLayers(distribution); }, true};
    };
    const QList<QList<Entry>> rows{
        {alignEntry(Icon::AlignLeft, LayerAlignment::Left), alignEntry(Icon::AlignHorizontalCenter, LayerAlignment::HorizontalCenter),
         alignEntry(Icon::AlignRight, LayerAlignment::Right),
         distributeEntry(Icon::DistributeHorizontalCenters, LayerDistribution::HorizontalCenters),
         distributeEntry(Icon::DistributeHorizontalSpacing, LayerDistribution::HorizontalSpacing)},
        {alignEntry(Icon::AlignTop, LayerAlignment::Top), alignEntry(Icon::AlignVerticalCenter, LayerAlignment::VerticalCenter),
         alignEntry(Icon::AlignBottom, LayerAlignment::Bottom),
         distributeEntry(Icon::DistributeVerticalCenters, LayerDistribution::VerticalCenters),
         distributeEntry(Icon::DistributeVerticalSpacing, LayerDistribution::VerticalSpacing)}};
    for (const QList<Entry>& entries : rows) {
        auto* line = new QHBoxLayout;
        line->setSpacing(token("size.alignPopup.buttonSpacing"));
        for (const Entry& entry : entries) {
            auto* button = new QToolButton(popup);
            button->setObjectName(QStringLiteral("AlignPopupButton"));
            button->setIcon(Icons::get(entry.icon));
            button->setToolTip(entry.title);
            button->setAccessibleName(entry.title);
            button->setEnabled(entry.distribute ? session_->canDistributeLayers() : session_->canAlignLayers());
            const auto run = entry.run;
            connect(button, &QToolButton::clicked, this, [this, run] {
                if (session_) run(session_.data());
            });
            line->addWidget(button);
        }
        column->addLayout(line);
    }
    popup->adjustSize();
    popup->move(align_->mapToGlobal(QPoint(0, align_->height() + token("size.customRatio.gap"))));
    popup->show();
}

void ToolHeaderBar::syncBrush() {
    const bool erasing = session_ && session_->brushErasing();
    title_->setText(tool_ == Tool::Brush && erasing ? tr("Eraser") : toolInfo(tool_).title);
    // Wide enough for the title in the style sheet's bold font, which the label's own hint can miss.
    title_->ensurePolished();
    title_->setMinimumWidth(title_->fontMetrics().horizontalAdvance(title_->text()) + 4);
    if (!session_) return;
    const BrushSettings& s = session_->brushSettings();
    const bool brush = tool_ == Tool::Brush;
    brushMode_->setVisible(brush);
    brushMode_->setCurrent(erasing ? 1 : 0);
    blurMode_->setVisible(tool_ == Tool::Blur);
    blurMode_->setCurrent(int(session_->blurMode()));
    healMode_->setVisible(tool_ == Tool::SpotHealing);
    healMode_->setCurrent(int(session_->spotHealingMode()));
    cloneAligned_->setVisible(tool_ == Tool::CloneStamp);
    cloneSample_->setVisible(tool_ == Tool::CloneStamp);
    cloneSample_->setCurrent(int(session_->cloneSettings().sample));
    healSample_->setVisible(tool_ == Tool::SpotHealing);
    healSample_->setCurrent(int(session_->spotHealingSample()));
    // Liquify moves the layer's own pixels, so only Blur and Smudge sample.
    blurSample_->setVisible(tool_ == Tool::Blur && session_->blurMode() != BlurToolMode::Liquify);
    blurSample_->setCurrent(int(session_->blurSample()));
    eyedropperSample_->setCurrent(int(session_->eyedropperSample()));
    {
        const QSignalBlocker blocker(cloneAligned_);
        cloneAligned_->setChecked(session_->cloneSettings().aligned);
    }
    // Liquify and Smudge have a strength; Blur too, and a radius of its own.
    opacity_->setTitle(tool_ == Tool::Blur ? tr("Strength") : tr("Opacity"));
    blurRadius_->setVisible(tool_ == Tool::Blur && session_->blurMode() == BlurToolMode::Blur);
    blurRadius_->setValue(int(std::lround(s.blurRadius)));
    // Smoothing, the pencil and pen pressure belong to the Brush; healing, cloning and smearing have their own feel.
    smoothing_->setVisible(brush);
    antialias_->setVisible(brush);
    size_->setValue(int(std::lround(s.diameter)));
    hardness_->setValue(int(std::lround(s.hardness * 100)));
    opacity_->setValue(int(std::lround(s.opacity * 100)));
    smoothing_->setValue(int(std::lround(s.smoothing)));
    // A pencil is always hard, so Hardness has nothing to do with Anti-alias off.
    hardness_->setEnabled(s.antialiased || !brush);
    const QSignalBlocker a(antialias_), b(pressureSize_), c(pressureOpacity_);
    antialias_->setChecked(s.antialiased);
    pressureSize_->setChecked(s.pressureSize);
    pressureOpacity_->setChecked(s.pressureOpacity);
    pressureSize_->setVisible(penSeen_ && brush);
    maskNote_->setVisible(session_->isMaskSelected());
    pressureOpacity_->setVisible(penSeen_ && brush);
}

namespace {

// The gradient's current colors over a checkerboard, so transparency reads as transparency.
class GradientSwatch : public QWidget {
public:
    using QWidget::QWidget;
    std::pair<QColor, QColor> colors{Qt::black, Qt::white};

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QRectF frame = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        QPainterPath shape;
        shape.addRoundedRect(frame, 3, 3);
        painter.setClipPath(shape);
        painter.fillRect(rect(), Theme::color(QStringLiteral("color.overlay.swatchBack")));
        const int tile = 4;
        for (int y = 0; y < height(); y += tile)
            for (int x = 0; x < width(); x += tile)
                if ((x / tile + y / tile) % 2 == 0) painter.fillRect(x, y, tile, tile, Theme::color(QStringLiteral("color.overlay.checker")));
        QLinearGradient fill(frame.topLeft(), frame.topRight());
        fill.setColorAt(0, colors.first);
        fill.setColorAt(1, colors.second);
        painter.fillRect(rect(), fill);
        painter.setClipping(false);
        painter.setPen(QPen(Theme::color(QStringLiteral("color.overlay.swatchEdge")), 1));
        painter.drawPath(shape);
    }
};

} // namespace

// The Gradient's bar (GradientControls.swift): shape, a swatch of its colors, which colors, Reverse and Opacity; while
// one is pending, Cancel and Apply.
QWidget* ToolHeaderBar::makeGradientControls() {
    auto* page = new QWidget(pages_);
    page->setObjectName(QStringLiteral("GradientControls"));
    auto* row = new QHBoxLayout(page);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(token("size.toolHeader.groupSpacing"));
    const auto change = [this](auto&& edit) {
        if (!session_) return;
        GradientSettings settings = session_->gradientSettings();
        edit(settings);
        session_->setGradientSettings(settings);
    };
    gradientShape_ = new SegmentedControl({tr("Linear"), tr("Radial")}, page);
    gradientShape_->setObjectName(QStringLiteral("GradientShape"));
    gradientShape_->setToolTip(tr("Linear runs along the line; Radial spreads out from the start point"));
    connect(gradientShape_, &SegmentedControl::picked, this,
            [change](int index) { change([&](GradientSettings& s) { s.shape = index == 1 ? GradientShape::Radial : GradientShape::Linear; }); });
    row->addWidget(gradientShape_, 0, Qt::AlignVCenter);
    auto* swatch = new GradientSwatch(page);
    swatch->setObjectName(QStringLiteral("GradientSwatch"));
    swatch->setFixedSize(token("size.toolHeader.gradientSwatchWidth"), token("size.toolHeader.gradientSwatchHeight"));
    gradientSwatch_ = swatch;
    row->addWidget(swatch, 0, Qt::AlignVCenter);
    gradientStyle_ = new QComboBox(page);
    gradientStyle_->setObjectName(QStringLiteral("GradientStyle"));
    gradientStyle_->addItem(tr("Foreground to Background"));
    gradientStyle_->addItem(tr("Foreground to Transparent"));
    gradientStyle_->setAccessibleName(tr("Colors"));
    connect(gradientStyle_, qOverload<int>(&QComboBox::activated), this, [change](int index) {
        change([&](GradientSettings& s) { s.style = index == 0 ? GradientStyle::ForegroundToBackground : GradientStyle::ForegroundToTransparent; });
    });
    row->addWidget(gradientStyle_, 0, Qt::AlignVCenter);
    gradientReverse_ = new QCheckBox(tr("Reverse"), page);
    gradientReverse_->setObjectName(QStringLiteral("GradientReverse"));
    gradientReverse_->setFocusPolicy(Qt::NoFocus);
    connect(gradientReverse_, &QCheckBox::toggled, this, [change](bool on) { change([&](GradientSettings& s) { s.reversed = on; }); });
    row->addWidget(gradientReverse_);
    gradientOpacity_ = new NumberControl(tr("Opacity"), 1, 100, true, QStringLiteral("%"), page);
    gradientOpacity_->setObjectName(QStringLiteral("GradientOpacity"));
    gradientOpacity_->setFieldToolTip(tr("Press 1–9 for 10–90%, 0 for 100%"));
    connect(gradientOpacity_, &NumberControl::valueEdited, this,
            [change](int value) { change([&](GradientSettings& s) { s.opacity = value / 100.0; }); });
    row->addWidget(gradientOpacity_);
    row->addStretch(1);
    gradientMask_ = new QLabel(tr("Mask"), page);
    gradientMask_->setObjectName(QStringLiteral("ToolHeaderNote"));
    row->addWidget(gradientMask_);
    gradientPending_ = new QWidget(page);
    auto* buttons = new QHBoxLayout(gradientPending_);
    buttons->setContentsMargins(0, 0, 0, 0);
    buttons->setSpacing(token("size.toolHeader.controlSpacing"));
    auto* cancel = new QPushButton(tr("Cancel"), gradientPending_);
    cancel->setObjectName(QStringLiteral("ToolHeaderButton"));
    auto* apply = new QPushButton(tr("Apply"), gradientPending_);
    apply->setObjectName(QStringLiteral("ToolHeaderButton"));
    apply->setAccessibleName(tr("Apply Gradient"));
    buttons->addWidget(cancel);
    buttons->addWidget(apply);
    connect(cancel, &QPushButton::clicked, this, [this] { if (session_) session_->cancelGradient(); });
    connect(apply, &QPushButton::clicked, this, [this] { if (session_) session_->commitGradient(); });
    row->addWidget(gradientPending_);
    return page;
}

void ToolHeaderBar::syncGradient() {
    if (!gradient_ || !session_) return;
    const GradientSettings& s = session_->gradientSettings();
    gradientShape_->setCurrent(s.shape == GradientShape::Radial ? 1 : 0);
    gradientStyle_->setCurrentIndex(s.style == GradientStyle::ForegroundToBackground ? 0 : 1);
    {
        const QSignalBlocker block(gradientReverse_);
        gradientReverse_->setChecked(s.reversed);
    }
    gradientOpacity_->setValue(int(std::lround(s.opacity * 100)));
    // The swatch shows the palette's colors, not the mask's black and white.
    std::pair<QColor, QColor> colors{session_->foregroundColor(), session_->backgroundColor()};
    if (s.style == GradientStyle::ForegroundToTransparent) {
        colors.second = colors.first;
        colors.second.setAlphaF(0);
    }
    if (s.reversed) std::swap(colors.first, colors.second);
    static_cast<GradientSwatch*>(gradientSwatch_)->colors = colors;
    gradientSwatch_->update();
    gradientMask_->setVisible(session_->isMaskSelected());
    gradientPending_->setVisible(session_->gradientEdit().has_value());
    gradient_->setEnabled(session_->document().has_value());
}

namespace {

// A stretch of line in a style, or the end of a thick line with a cap, for the Shape bar's menus.
QIcon lineSample(std::optional<ShapeLineStyle> style, std::optional<ShapeLineCap> cap, const QColor& ink) {
    const QSize size = style ? QSize(int(Theme::size(QStringLiteral("size.toolHeader.lineSampleWidth"))),
                                     int(Theme::size(QStringLiteral("size.toolHeader.lineSampleHeight"))))
                             : QSize(18, 14);
    QPixmap pixmap(size * 2);
    pixmap.setDevicePixelRatio(2);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    if (style) {
        strokeShapeLine(painter, QPointF(2, size.height() / 2.0), QPointF(size.width() - 2, size.height() / 2.0), 2, *style,
                        ShapeLineCap::Round, ink);
    } else {
        QPainterPath center;
        center.moveTo(0, 7);
        center.lineTo(10, 7);
        QPainterPathStroker stroker;
        stroker.setWidth(11);
        stroker.setCapStyle(*cap == ShapeLineCap::Round ? Qt::RoundCap : Qt::SquareCap);
        painter.setPen(QPen(ink, 1.5));
        painter.drawPath(stroker.createStroke(center));
        painter.drawPath(center);
        painter.setPen(Qt::NoPen);
        painter.setBrush(ink);
        painter.drawEllipse(QPointF(10, 7), 2, 2);
    }
    return QIcon(pixmap);
}

void showSwatch(QToolButton* swatch, const QColor& color) {
    swatch->setStyleSheet(QStringLiteral("QToolButton { background: %1; border: 1px solid rgba(128, 128, 128, 0.6); border-radius: 4px; }")
                              .arg(color.name()));
}

} // namespace

// The Shape's bar (ShapeControls.swift): the kind, the fill (a line's color), and a rectangle's or ellipse's inside
// stroke and corner radius, or a line's width, dashes and caps. With a shape selected they edit it; otherwise the next.
QWidget* ToolHeaderBar::makeShapeControls() {
    auto* page = new QWidget(pages_);
    page->setObjectName(QStringLiteral("ShapeControls"));
    auto* row = new QHBoxLayout(page);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(token("size.toolHeader.groupSpacing"));
    const auto group = [page]() {
        auto* widget = new QWidget(page);
        auto* layout = new QHBoxLayout(widget);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(token("size.toolHeader.controlSpacing"));
        return std::pair(widget, layout);
    };
    const auto swatchButton = [page](const QString& name) {
        auto* button = new QToolButton(page);
        button->setObjectName(name);
        button->setFixedSize(token("size.toolHeader.shapeSwatch"), token("size.toolHeader.shapeSwatch"));
        button->setFocusPolicy(Qt::NoFocus);
        return button;
    };
    const auto styleDrag = [this](NumberControl* control) {
        connect(control, &NumberControl::dragStarted, this, [this] { if (session_) session_->beginShapeStyleEdit(); });
        connect(control, &NumberControl::dragFinished, this, [this] { if (session_) session_->finishShapeStyleEdit(); });
    };

    shapeKind_ = new SegmentedControl({tr("Rectangle"), tr("Ellipse"), tr("Line")}, page);
    shapeKind_->setObjectName(QStringLiteral("ShapeKind"));
    shapeKind_->setToolTip(tr("Shift-U (or Tab) steps through Rectangle, Ellipse and Line"));
    connect(shapeKind_, &SegmentedControl::picked, this, [this](int index) {
        if (session_) session_->setShapeKind(index == 0 ? ShapeKind::Rectangle : index == 1 ? ShapeKind::Ellipse : ShapeKind::Line);
    });
    row->addWidget(shapeKind_, 0, Qt::AlignVCenter);

    {
        auto [widget, layout] = group();
        shapeFillLabel_ = new QLabel(tr("Fill"), widget);
        shapeFillLabel_->setObjectName(QStringLiteral("ToolHeaderLabel"));
        layout->addWidget(shapeFillLabel_);
        shapeFill_ = swatchButton(QStringLiteral("ShapeFill"));
        shapeFill_->setAccessibleName(tr("Fill color"));
        connect(shapeFill_, &QToolButton::clicked, this, [this] { if (session_) session_->openShapeFillPicker(); });
        layout->addWidget(shapeFill_);
        row->addWidget(widget);
    }
    {
        auto [widget, layout] = group();
        shapeStrokeGroup_ = widget;
        auto* label = new QLabel(tr("Stroke"), widget);
        label->setObjectName(QStringLiteral("ToolHeaderLabel"));
        layout->addWidget(label);
        shapeStroke_ = swatchButton(QStringLiteral("ShapeStroke"));
        shapeStroke_->setAccessibleName(tr("Stroke color"));
        connect(shapeStroke_, &QToolButton::clicked, this, [this] { if (session_) session_->openShapeStrokePicker(); });
        layout->addWidget(shapeStroke_);
        shapeStrokeWidth_ = new NumberControl(tr("Width"), 0, 5000, true, QStringLiteral("px"), widget);
        shapeStrokeWidth_->setObjectName(QStringLiteral("ShapeStrokeWidth"));
        shapeStrokeWidth_->setSliderMaximum(50);
        shapeStrokeWidth_->setFieldToolTip(tr("Stroke drawn inside the shape, in pixels. 0 draws none"));
        connect(shapeStrokeWidth_, &NumberControl::valueEdited, this, [this](int value) { if (session_) session_->setDisplayedStrokeWidth(value); });
        styleDrag(shapeStrokeWidth_);
        layout->addWidget(shapeStrokeWidth_);
        row->addWidget(widget);
    }
    {
        auto [widget, layout] = group();
        shapeLineGroup_ = widget;
        layout->setSpacing(token("size.toolHeader.groupSpacing"));
        shapeLineWidth_ = new NumberControl(tr("Width"), 1, 5000, true, QStringLiteral("px"), widget);
        shapeLineWidth_->setObjectName(QStringLiteral("ShapeLineWidth"));
        shapeLineWidth_->setSliderMaximum(50);
        connect(shapeLineWidth_, &NumberControl::valueEdited, this, [this](int value) { if (session_) session_->setDisplayedLineWidth(value); });
        styleDrag(shapeLineWidth_);
        layout->addWidget(shapeLineWidth_);
        const QColor ink = palette().color(QPalette::WindowText);
        auto* styleLabel = new QLabel(tr("Style"), widget);
        styleLabel->setObjectName(QStringLiteral("ToolHeaderLabel"));
        layout->addWidget(styleLabel);
        shapeLineStyle_ = new QComboBox(widget);
        shapeLineStyle_->setObjectName(QStringLiteral("ShapeLineStyle"));
        shapeLineStyle_->setIconSize(QSize(token("size.toolHeader.lineSampleWidth"), token("size.toolHeader.lineSampleHeight")));
        for (ShapeLineStyle style : {ShapeLineStyle::Solid, ShapeLineStyle::Dotted, ShapeLineStyle::Dashed, ShapeLineStyle::LongDash}) {
            shapeLineStyle_->addItem(lineSample(style, std::nullopt, ink), QString(), int(style));
            shapeLineStyle_->setItemData(shapeLineStyle_->count() - 1, shapeLineStyleName(style), Qt::AccessibleTextRole);
            shapeLineStyle_->setItemData(shapeLineStyle_->count() - 1, shapeLineStyleName(style), Qt::ToolTipRole);
        }
        connect(shapeLineStyle_, qOverload<int>(&QComboBox::activated), this, [this](int index) {
            if (session_) session_->setDisplayedLineStyle(ShapeLineStyle(shapeLineStyle_->itemData(index).toInt()));
        });
        layout->addWidget(shapeLineStyle_);
        auto* capLabel = new QLabel(tr("Cap"), widget);
        capLabel->setObjectName(QStringLiteral("ToolHeaderLabel"));
        layout->addWidget(capLabel);
        shapeLineCap_ = new QComboBox(widget);
        shapeLineCap_->setObjectName(QStringLiteral("ShapeLineCap"));
        for (ShapeLineCap cap : {ShapeLineCap::Square, ShapeLineCap::Round})
            shapeLineCap_->addItem(lineSample(std::nullopt, cap, ink), shapeLineCapName(cap), int(cap));
        connect(shapeLineCap_, qOverload<int>(&QComboBox::activated), this, [this](int index) {
            if (session_) session_->setDisplayedLineCap(ShapeLineCap(shapeLineCap_->itemData(index).toInt()));
        });
        layout->addWidget(shapeLineCap_);
        row->addWidget(widget);
    }
    {
        auto [widget, layout] = group();
        shapeRadiusGroup_ = widget;
        layout->setSpacing(token("size.toolHeader.groupSpacing"));
        shapeRadius_ = new NumberControl(tr("Radius"), 0, 5000, true, QStringLiteral("px"), widget);
        shapeRadius_->setObjectName(QStringLiteral("ShapeRadius"));
        shapeRadius_->setSliderMaximum(200);
        shapeRadius_->setFieldToolTip(tr("Round the rectangle's corners by this many pixels; 0 keeps them square"));
        connect(shapeRadius_, &NumberControl::valueEdited, this, [this](int value) { if (session_) session_->setDisplayedCornerRadius(value); });
        styleDrag(shapeRadius_);
        layout->addWidget(shapeRadius_);
        shapeSmoothing_ = new QCheckBox(tr("Smooth Corners"), widget);
        shapeSmoothing_->setObjectName(QStringLiteral("ShapeSmoothing"));
        shapeSmoothing_->setFocusPolicy(Qt::NoFocus);
        connect(shapeSmoothing_, &QCheckBox::toggled, this, [this](bool on) { if (session_) session_->setDisplayedShapeSmoothing(on); });
        layout->addWidget(shapeSmoothing_);
        row->addWidget(widget);
    }
    row->addStretch(1);
    return page;
}

void ToolHeaderBar::syncShape() {
    if (!shape_ || !session_) return;
    const ShapeKind kind = session_->shapeKind();
    shapeKind_->setCurrent(kind == ShapeKind::Rectangle ? 0 : kind == ShapeKind::Ellipse ? 1 : 2);
    // A selected rectangle or ellipse takes the fill, stroke and radius unless Line is chosen; the line bar is the
    // line being drawn, then the line just made.
    const Layer* shapeLayer = session_->editingShapeLayer();
    const bool editsSelection = shapeLayer && kind != ShapeKind::Line;
    const bool editsLine = session_->editingLineLayer() && (kind == ShapeKind::Line || !shapeLayer);
    const bool showsLine = kind == ShapeKind::Line || editsLine;
    const bool showsStroke = !showsLine && (editsSelection || kind != ShapeKind::Line);
    bool showsRadius = !showsLine;
    if (showsRadius) {
        const auto style = shapeLayer ? liveShape(*shapeLayer) : std::nullopt;
        showsRadius = style ? style->kind == ShapeKind::Rectangle : kind == ShapeKind::Rectangle;
    }
    shapeFillLabel_->setText(showsStroke ? tr("Fill") : tr("Color"));
    shapeFill_->setToolTip(editsLine ? tr("Color of the selected line")
                           : kind == ShapeKind::Line ? tr("Color of the next line")
                           : editsSelection ? tr("Fill color of the selected shape")
                                            : tr("Shapes fill with the foreground color; click to change it"));
    showSwatch(shapeFill_, session_->displayedShapeFill());
    showSwatch(shapeStroke_, session_->displayedShapeStroke());
    shapeStrokeGroup_->setVisible(showsStroke);
    shapeLineGroup_->setVisible(showsLine);
    shapeRadiusGroup_->setVisible(showsRadius);
    shapeStrokeWidth_->setValue(int(std::lround(session_->displayedStrokeWidth())));
    shapeLineWidth_->setValue(int(std::lround(session_->displayedLineWidth())));
    shapeLineStyle_->setCurrentIndex(shapeLineStyle_->findData(int(session_->displayedLineStyle())));
    shapeLineCap_->setCurrentIndex(shapeLineCap_->findData(int(session_->displayedLineCap())));
    shapeRadius_->setValue(int(std::lround(session_->displayedCornerRadius())));
    {
        const QSignalBlocker block(shapeSmoothing_);
        shapeSmoothing_->setChecked(session_->displayedShapeSmoothing());
    }
    shapeSmoothing_->setEnabled(session_->displayedCornerRadius() > 0);
    shapeSmoothing_->setToolTip(session_->displayedCornerRadius() <= 0 ? tr("Set a radius above 0 to use smooth corners.")
                                                                       : tr("Use smooth squircle corners at 60% smoothing"));
    shape_->setEnabled(session_->document().has_value());
}

// The Pen and Node bar: the fill and stroke of the selected path (or the next one), the stroke's width, where it
// sits, its ends, corners and dashes; with the Node tool, the selected points' kind.
// The Artboard tool's bar: the selected artboard's size and background, a new one beside it, the canvas fitted to all.
QWidget* ToolHeaderBar::makeArtboardControls() {
    auto* page = new QWidget(pages_);
    page->setObjectName(QStringLiteral("ArtboardControls"));
    auto* row = new QHBoxLayout(page);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(token("size.toolHeader.groupSpacing"));
    artboardSize_ = new QLabel(page);
    artboardSize_->setObjectName(QStringLiteral("ArtboardSize"));
    row->addWidget(artboardSize_);
    artboardTransparent_ = new QCheckBox(tr("Transparent"), page);
    artboardTransparent_->setObjectName(QStringLiteral("ArtboardTransparent"));
    artboardTransparent_->setFocusPolicy(Qt::NoFocus);
    artboardTransparent_->setToolTip(tr("No background: what's under the artboard shows, and exports stay clear"));
    connect(artboardTransparent_, &QCheckBox::toggled, this, [this](bool on) {
        if (!session_ || !session_->document()) return;
        if (const Layer* board = artboardOf(*session_->document(), session_->document()->activeLayerID))
            session_->setArtboardBackground(board->id, on ? std::nullopt : std::optional<QColor>(Qt::white));
    });
    row->addWidget(artboardTransparent_);
    const auto button = [&](const QString& text, const QString& name, auto action) {
        auto* b = new QPushButton(text, page);
        b->setObjectName(QStringLiteral("ToolHeaderButton"));
        b->setProperty("action", name);
        b->setFocusPolicy(Qt::NoFocus);
        connect(b, &QPushButton::clicked, this, action);
        row->addWidget(b);
    };
    button(tr("New Artboard"), QStringLiteral("new"), [this] { if (session_) session_->addArtboard(); });
    button(tr("Fit Canvas"), QStringLiteral("fit"), [this] { if (session_) session_->fitCanvasToArtboards(); });
    row->addStretch(1);
    return page;
}

void ToolHeaderBar::syncArtboard() {
    if (!artboard_ || tool_ != Tool::Artboard) return;
    const Layer* board = session_ && session_->document() ? artboardOf(*session_->document(), session_->document()->activeLayerID) : nullptr;
    const auto frame = board ? artboard(*board) : std::nullopt;
    artboardSize_->setText(frame ? tr("%1 × %2 px").arg(qRound(frame->rect.width())).arg(qRound(frame->rect.height())) : tr("No artboard selected"));
    const QSignalBlocker block(artboardTransparent_);
    artboardTransparent_->setEnabled(frame.has_value());
    artboardTransparent_->setChecked(frame && !frame->background);
}

QWidget* ToolHeaderBar::makeVectorControls() {
    auto* page = new QWidget(pages_);
    page->setObjectName(QStringLiteral("VectorControls"));
    auto* row = new QHBoxLayout(page);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(token("size.toolHeader.groupSpacing"));
    const auto group = [page]() {
        auto* widget = new QWidget(page);
        auto* layout = new QHBoxLayout(widget);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(token("size.toolHeader.controlSpacing"));
        return std::pair(widget, layout);
    };
    const auto swatchButton = [page](const QString& name) {
        auto* button = new QToolButton(page);
        button->setObjectName(name);
        button->setFixedSize(token("size.toolHeader.shapeSwatch"), token("size.toolHeader.shapeSwatch"));
        button->setFocusPolicy(Qt::NoFocus);
        return button;
    };
    const auto restyle = [this](auto&& change) {
        if (!session_) return;
        VectorStyle style = session_->displayedVectorStyle();
        if (style.strokes.isEmpty()) {
            VectorStroke stroke;
            stroke.paint = VectorPaint::none();
            style.strokes.append(stroke);
        }
        change(style);
        session_->setDisplayedVectorStyle(style);
    };
    const auto combo = [page](const QString& name, const QStringList& items, const QString& tip) {
        auto* box = new QComboBox(page);
        box->setObjectName(name);
        box->addItems(items);
        box->setToolTip(tip);
        box->setFocusPolicy(Qt::NoFocus);
        return box;
    };
    {
        auto [widget, layout] = group();
        vectorFillOn_ = new QCheckBox(tr("Fill"), widget);
        vectorFillOn_->setObjectName(QStringLiteral("VectorFillOn"));
        vectorFillOn_->setFocusPolicy(Qt::NoFocus);
        connect(vectorFillOn_, &QCheckBox::toggled, this, [this, restyle](bool on) {
            restyle([&](VectorStyle& style) {
                if (style.fills.isEmpty()) style.fills.append(VectorPaint::solid(session_->foregroundColor()));
                style.fills.last().kind = on ? (style.fills.last().stops.isEmpty() ? PaintKind::Solid : style.fills.last().kind) : PaintKind::None;
                if (on && style.fills.last().kind == PaintKind::None) style.fills.last().kind = PaintKind::Solid;
            });
        });
        layout->addWidget(vectorFillOn_);
        vectorFill_ = swatchButton(QStringLiteral("VectorFill"));
        vectorFill_->setAccessibleName(tr("Fill color"));
        vectorFill_->setToolTip(tr("Fill color"));
        connect(vectorFill_, &QToolButton::clicked, this, [this] { if (session_) session_->openVectorColorPicker(true); });
        layout->addWidget(vectorFill_);
        row->addWidget(widget);
    }
    {
        auto [widget, layout] = group();
        vectorStrokeOn_ = new QCheckBox(tr("Stroke"), widget);
        vectorStrokeOn_->setObjectName(QStringLiteral("VectorStrokeOn"));
        vectorStrokeOn_->setFocusPolicy(Qt::NoFocus);
        connect(vectorStrokeOn_, &QCheckBox::toggled, this, [restyle](bool on) {
            restyle([&](VectorStyle& style) { style.strokes.last().paint.kind = on ? PaintKind::Solid : PaintKind::None; });
        });
        layout->addWidget(vectorStrokeOn_);
        vectorStroke_ = swatchButton(QStringLiteral("VectorStroke"));
        vectorStroke_->setAccessibleName(tr("Stroke color"));
        vectorStroke_->setToolTip(tr("Stroke color"));
        connect(vectorStroke_, &QToolButton::clicked, this, [this] { if (session_) session_->openVectorColorPicker(false); });
        layout->addWidget(vectorStroke_);
        vectorWidth_ = new NumberControl(tr("Width"), 0, 1000, true, QStringLiteral("px"), widget);
        vectorWidth_->setObjectName(QStringLiteral("VectorStrokeWidth"));
        vectorWidth_->setSliderMaximum(50);
        connect(vectorWidth_, &NumberControl::valueEdited, this, [restyle](int value) {
            restyle([&](VectorStyle& style) { style.strokes.last().width = value; });
        });
        connect(vectorWidth_, &NumberControl::dragStarted, this, [this] { if (session_) session_->beginVectorStyleEdit(); });
        connect(vectorWidth_, &NumberControl::dragFinished, this, [this] { if (session_) session_->finishVectorStyleEdit(); });
        layout->addWidget(vectorWidth_);
        row->addWidget(widget);
    }
    {
        auto [widget, layout] = group();
        vectorAlign_ = combo(QStringLiteral("VectorStrokeAlign"), {tr("Center"), tr("Inside"), tr("Outside")},
                             tr("Where the stroke sits on the path (inside and outside apply to closed paths)"));
        connect(vectorAlign_, qOverload<int>(&QComboBox::activated), this, [restyle](int index) {
            restyle([&](VectorStyle& style) { style.strokes.last().align = StrokeAlign(index); });
        });
        layout->addWidget(vectorAlign_);
        vectorCap_ = combo(QStringLiteral("VectorStrokeCap"), {tr("Butt Cap"), tr("Round Cap"), tr("Square Cap")}, tr("How open ends finish"));
        connect(vectorCap_, qOverload<int>(&QComboBox::activated), this, [restyle](int index) {
            restyle([&](VectorStyle& style) { style.strokes.last().cap = index == 1 ? Qt::RoundCap : index == 2 ? Qt::SquareCap : Qt::FlatCap; });
        });
        layout->addWidget(vectorCap_);
        vectorJoin_ = combo(QStringLiteral("VectorStrokeJoin"), {tr("Miter Join"), tr("Round Join"), tr("Bevel Join")}, tr("How corners are drawn"));
        connect(vectorJoin_, qOverload<int>(&QComboBox::activated), this, [restyle](int index) {
            restyle([&](VectorStyle& style) { style.strokes.last().join = index == 1 ? Qt::RoundJoin : index == 2 ? Qt::BevelJoin : Qt::MiterJoin; });
        });
        layout->addWidget(vectorJoin_);
        vectorDash_ = combo(QStringLiteral("VectorStrokeDash"), {tr("Solid"), tr("Dashed"), tr("Dotted")}, tr("Dashes along the stroke"));
        connect(vectorDash_, qOverload<int>(&QComboBox::activated), this, [restyle](int index) {
            restyle([&](VectorStyle& style) {
                VectorStroke& stroke = style.strokes.last();
                stroke.dashes = index == 1 ? QList<double>{3, 2} : index == 2 ? QList<double>{0.01, 2} : QList<double>{};
                if (index == 2) stroke.cap = Qt::RoundCap;
            });
        });
        layout->addWidget(vectorDash_);
        row->addWidget(widget);
    }
    {
        auto [widget, layout] = group();
        vectorNodeGroup_ = widget;
        auto* label = new QLabel(tr("Points"), widget);
        label->setObjectName(QStringLiteral("ToolHeaderLabel"));
        layout->addWidget(label);
        vectorNodeKind_ = new SegmentedControl({tr("Corner"), tr("Smooth"), tr("Symmetric")}, widget);
        vectorNodeKind_->setObjectName(QStringLiteral("VectorNodeKind"));
        vectorNodeKind_->setToolTip(tr("Corner points have free or no handles; smooth ones keep both in line; symmetric ones also the same length"));
        connect(vectorNodeKind_, &SegmentedControl::picked, this, [this](int index) {
            if (session_) session_->setSelectedNodeKind(index == 0 ? NodeKind::Sharp : index == 1 ? NodeKind::Smooth : NodeKind::Symmetric);
        });
        layout->addWidget(vectorNodeKind_);
        row->addWidget(widget);
    }
    row->addStretch(1);
    return page;
}

void ToolHeaderBar::syncVector() {
    if (!vector_ || !session_) return;
    const VectorStyle style = session_->displayedVectorStyle();
    const bool filled = !style.fills.isEmpty() && style.fills.last().kind != PaintKind::None;
    const bool stroked = !style.strokes.isEmpty() && style.strokes.last().paint.kind != PaintKind::None;
    {
        const QSignalBlocker a(vectorFillOn_), b(vectorStrokeOn_);
        vectorFillOn_->setChecked(filled);
        vectorStrokeOn_->setChecked(stroked);
    }
    showSwatch(vectorFill_, style.fills.isEmpty() ? session_->foregroundColor() : style.fills.last().color);
    showSwatch(vectorStroke_, style.strokes.isEmpty() ? QColor(Qt::black) : style.strokes.last().paint.color);
    vectorFill_->setEnabled(true);
    const VectorStroke stroke = style.strokes.isEmpty() ? VectorStroke() : style.strokes.last();
    vectorWidth_->setValue(int(std::lround(stroke.width)));
    vectorAlign_->setCurrentIndex(int(stroke.align));
    vectorCap_->setCurrentIndex(stroke.cap == Qt::RoundCap ? 1 : stroke.cap == Qt::SquareCap ? 2 : 0);
    vectorJoin_->setCurrentIndex(stroke.join == Qt::RoundJoin ? 1 : stroke.join == Qt::BevelJoin ? 2 : 0);
    vectorDash_->setCurrentIndex(stroke.dashes.isEmpty() ? 0 : stroke.dashes.first() < 0.1 ? 2 : 1);
    for (QWidget* w : std::initializer_list<QWidget*>{vectorWidth_, vectorAlign_, vectorCap_, vectorJoin_, vectorDash_, vectorStroke_}) w->setEnabled(stroked);
    // Points: the kind the selected ones share, with the Node tool.
    const auto& selected = session_->selectedNodes();
    vectorNodeGroup_->setVisible(tool_ == Tool::Node && !selected.isEmpty());
    if (!selected.isEmpty()) {
        const VectorPath path = session_->nodePath();
        const auto& ref = selected.first();
        if (ref.contour < path.contours.size() && ref.node < path.contours[ref.contour].nodes.size()) {
            const VectorNode& node = path.contours[ref.contour].nodes[ref.node];
            vectorNodeKind_->setCurrent(!node.hasIn() && !node.hasOut() ? 0 : node.kind == NodeKind::Symmetric ? 2 : node.kind == NodeKind::Smooth ? 1 : 0);
        }
    }
    vector_->setEnabled(session_->document().has_value());
}

// The Type bar (TypeControls.swift): face, size and color (of the selected letters while typing), alignment, tracking
// and leading; Cancel and Done while typing, otherwise Edit Text for a selected text layer.
QWidget* ToolHeaderBar::makeTypeControls() {
    auto* page = new QWidget(pages_);
    page->setObjectName(QStringLiteral("TypeControls"));
    auto* row = new QHBoxLayout(page);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(token("size.toolHeader.groupSpacing"));
    typeFont_ = new FontPicker(page);
    typeFont_->setFixedWidth(token("size.toolHeader.typeFont"));
    typeFont_->setToolTip(tr("Font face"));
    typeFont_->setFocusPolicy(Qt::ClickFocus);
    // The open list tries each highlighted face on the text; closing without one puts the text back as it was.
    connect(typeFont_, &FontPicker::previewed, this, [this](const QString& name) {
        if (!session_) return;
        if (!fontPreviewBase_) fontPreviewBase_ = session_->currentTextStyle();
        const TextStyle base = *fontPreviewBase_;
        session_->changeTextStyle([&](TextStyle& style, int start, int length) {
            style = base;
            style.setFont(name, start, length);
        });
    });
    connect(typeFont_, &FontPicker::reverted, this, [this] {
        if (session_ && fontPreviewBase_) {
            const TextStyle base = *fontPreviewBase_;
            session_->changeTextStyle([&](TextStyle& style, int, int) { style = base; });
        }
        fontPreviewBase_.reset();
    });
    connect(typeFont_, &FontPicker::chosen, this, [this](const QString& name) {
        if (!session_) return;
        const std::optional<TextStyle> base = std::exchange(fontPreviewBase_, std::nullopt);
        session_->changeTextStyle([&](TextStyle& style, int start, int length) {
            if (base) style = *base;
            style.setFont(name, start, length);
        });
    });
    row->addWidget(typeFont_, 0, Qt::AlignVCenter);
    typeSize_ = new NumberControl(tr("Size"), 1, 2000, false, QStringLiteral("px"), page);
    typeSize_->setObjectName(QStringLiteral("TypeSize"));
    connect(typeSize_, &NumberControl::valueEdited, this, [this](int value) {
        if (session_) session_->changeTextStyle([&](TextStyle& style, int, int) { style.fontSize = value; });
    });
    row->addWidget(typeSize_);
    {
        auto* group = new QWidget(page);
        auto* layout = new QHBoxLayout(group);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(token("size.toolHeader.controlSpacing"));
        auto* label = new QLabel(tr("Color"), group);
        label->setObjectName(QStringLiteral("ToolHeaderLabel"));
        layout->addWidget(label);
        typeColor_ = new QToolButton(group);
        typeColor_->setObjectName(QStringLiteral("TypeColor"));
        typeColor_->setFixedSize(token("size.toolHeader.shapeSwatch"), token("size.toolHeader.shapeSwatch"));
        typeColor_->setFocusPolicy(Qt::NoFocus);
        typeColor_->setToolTip(tr("Text color"));
        typeColor_->setAccessibleName(tr("Text color"));
        connect(typeColor_, &QToolButton::clicked, this, [this] { if (session_) session_->openTextColorPicker(); });
        layout->addWidget(typeColor_);
        row->addWidget(group);
    }
    typeAlignment_ = new SegmentedControl({QString(), QString(), QString()}, page);
    typeAlignment_->setObjectName(QStringLiteral("TypeAlignment"));
    {
        const Icon icons[3] = {Icon::AlignLeft, Icon::AlignHorizontalCenter, Icon::AlignRight};
        const QString tips[3] = {tr("Align left"), tr("Align center"), tr("Align right")};
        const QList<QPushButton*> buttons = typeAlignment_->findChildren<QPushButton*>();
        for (int index = 0; index < 3 && index < buttons.size(); ++index) {
            buttons[index]->setIcon(Icons::get(icons[index]));
            buttons[index]->setAccessibleName(tips[index]);
            typeAlignment_->setSegmentToolTip(index, tips[index]);
        }
    }
    connect(typeAlignment_, &SegmentedControl::picked, this, [this](int index) {
        if (!session_) return;
        const TextAlignment alignment = index == 1 ? TextAlignment::Center : index == 2 ? TextAlignment::Right : TextAlignment::Left;
        session_->changeTextStyle([&](TextStyle& style, int, int) { style.alignment = alignment; });
    });
    row->addWidget(typeAlignment_, 0, Qt::AlignVCenter);
    typeTracking_ = new NumberControl(tr("Tracking"), -100, 1000, false, QString(), page);
    typeTracking_->setObjectName(QStringLiteral("TypeTracking"));
    connect(typeTracking_, &NumberControl::valueEdited, this, [this](int value) {
        if (session_) session_->changeTextStyle([&](TextStyle& style, int, int) { style.tracking = value; });
    });
    row->addWidget(typeTracking_);
    typeLeading_ = new NumberControl(tr("Leading"), 0, 5000, false, QString(), page);
    typeLeading_->setObjectName(QStringLiteral("TypeLeading"));
    typeLeading_->setFieldToolTip(tr("Line height, baseline to baseline. 0 is Auto: 120% of the font size."));
    connect(typeLeading_, &NumberControl::valueEdited, this, [this](int value) {
        if (session_) session_->changeTextStyle([&](TextStyle& style, int, int) { style.leading = value; });
    });
    row->addWidget(typeLeading_);
    row->addStretch(1);
    typeEditing_ = new QWidget(page);
    {
        auto* buttons = new QHBoxLayout(typeEditing_);
        buttons->setContentsMargins(0, 0, 0, 0);
        buttons->setSpacing(token("size.toolHeader.controlSpacing"));
        auto* cancel = new QPushButton(tr("Cancel"), typeEditing_);
        cancel->setObjectName(QStringLiteral("ToolHeaderButton"));
        auto* done = new QPushButton(tr("Done"), typeEditing_);
        done->setObjectName(QStringLiteral("ToolHeaderButton"));
        connect(cancel, &QPushButton::clicked, this, [this] { if (session_) session_->cancelText(); });
        connect(done, &QPushButton::clicked, this, [this] { if (session_) session_->finishText(); });
        buttons->addWidget(cancel);
        buttons->addWidget(done);
    }
    row->addWidget(typeEditing_);
    typeEdit_ = new QPushButton(tr("Edit Text"), page);
    typeEdit_->setObjectName(QStringLiteral("ToolHeaderButton"));
    connect(typeEdit_, &QPushButton::clicked, this, [this] { if (session_) session_->editActiveText(); });
    row->addWidget(typeEdit_);
    return page;
}

void ToolHeaderBar::syncType() {
    if (!type_ || !session_) return;
    syncingType_ = true;
    const TextStyle style = session_->currentTextStyle();
    const auto& draft = session_->textDraft();
    // The face of the selected letters, or of the letter before the caret.
    QString face = style.fontName;
    if (draft) {
        if (draft->selectionLength > 0) face = draft->style.uniformFontName(draft->selectionStart, draft->selectionLength).value_or(QString());
        else if (!draft->style.content.isEmpty()) face = draft->style.fontNameAt(std::max(0, draft->selectionStart - 1));
    }
    typeFont_->setFontName(face);
    typeSize_->setValue(int(std::lround(style.fontSize)));
    showSwatch(typeColor_, session_->typeColor());
    typeAlignment_->setCurrent(style.alignment == TextAlignment::Center ? 1 : style.alignment == TextAlignment::Right ? 2 : 0);
    typeTracking_->setValue(int(std::lround(style.tracking)));
    typeLeading_->setValue(int(std::lround(style.leading)));
    typeEditing_->setVisible(draft.has_value());
    typeEdit_->setVisible(!draft);
    typeEdit_->setEnabled(session_->activeLayer() && liveText(*session_->activeLayer()));
    type_->setEnabled(session_->document().has_value());
    syncingType_ = false;
}

} // namespace pe
