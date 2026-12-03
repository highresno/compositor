#include "ui/ToolHeaderBar.h"

#include "document/EditorSession.h"
#include "icons/IconProvider.h"
#include "theme/Theme.h"
#include "ui/Controls.h"

#include <QCheckBox>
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
    layout->addWidget(pages_, 1);
    setTool(Tool::Idle);
}

void ToolHeaderBar::setSession(EditorSession* session) {
    if (session_) disconnect(session_, nullptr, this, nullptr);
    session_ = session;
    if (session_) {
        connect(session_, &EditorSession::brushSettingsChanged, this, &ToolHeaderBar::syncBrush);
        connect(session_, &EditorSession::activeLayerChanged, this, &ToolHeaderBar::syncBrush);
        connect(session_, &EditorSession::documentChanged, this, &ToolHeaderBar::syncBrush);
    }
    syncBrush();
}

void ToolHeaderBar::setTool(Tool tool) {
    tool_ = tool;
    pages_->setCurrentWidget(tool == Tool::Brush ? brush_ : empty_);
    syncBrush();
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
