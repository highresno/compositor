#include "ui/ToolHeaderBar.h"

#include "document/EditorSession.h"
#include "icons/IconProvider.h"
#include "theme/Theme.h"
#include "ui/Controls.h"

#include <QApplication>
#include <QCheckBox>
#include <QKeyEvent>
#include <QPushButton>
#include <QHBoxLayout>
#include <QLabel>
#include <QStackedWidget>
#include <QToolButton>
#include <cmath>

namespace pe {

namespace {
int token(const char* key) { return int(Theme::size(QString::fromLatin1(key))); }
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
    }
    syncBrush();
    syncSelection();
}

void ToolHeaderBar::setTool(Tool tool) {
    tool_ = tool;
    const bool selecting = tool == Tool::Marquee || tool == Tool::Lasso;
    pages_->setCurrentWidget(tool == Tool::Brush ? brush_ : selecting ? selection_ : empty_);
    syncBrush();
    syncSelection();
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

    selectionMode_ = new SegmentedControl({tr("New"), tr("Add"), tr("Subtract")}, page);
    selectionMode_->setToolTip(tr("Hold Shift to add or Alt to subtract for one outline"));
    connect(selectionMode_, &SegmentedControl::picked, this, [this](int index) {
        if (!session_) return;
        session_->selectionModeChoice = index == 1 ? SelectionMode::Add : index == 2 ? SelectionMode::Subtract : SelectionMode::Replace;
        syncSelection();
    });
    row->addWidget(selectionMode_, 0, Qt::AlignVCenter);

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
    if (!session_) return;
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

void ToolHeaderBar::syncBrush() {
    const bool erasing = session_ && session_->brushErasing();
    title_->setText(tool_ == Tool::Brush && erasing ? tr("Eraser") : toolInfo(tool_).title);
    if (!session_) return;
    const BrushSettings& s = session_->brushSettings();
    brushMode_->setCurrent(erasing ? 1 : 0);
    size_->setValue(int(std::lround(s.diameter)));
    hardness_->setValue(int(std::lround(s.hardness * 100)));
    opacity_->setValue(int(std::lround(s.opacity * 100)));
    smoothing_->setValue(int(std::lround(s.smoothing)));
    // A pencil is always hard, so Hardness has nothing to do with Anti-alias off.
    hardness_->setEnabled(s.antialiased);
    const QSignalBlocker a(antialias_), b(pressureSize_), c(pressureOpacity_);
    antialias_->setChecked(s.antialiased);
    pressureSize_->setChecked(s.pressureSize);
    pressureOpacity_->setChecked(s.pressureOpacity);
    pressureSize_->setVisible(penSeen_);
    maskNote_->setVisible(session_->isMaskSelected());
    pressureOpacity_->setVisible(penSeen_);
}

} // namespace pe
