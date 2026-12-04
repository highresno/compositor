#include "ui/ToolRail.h"

#include "theme/Theme.h"

#include <QButtonGroup>
#include <QGridLayout>
#include <QResizeEvent>
#include <QToolButton>
#include <QVBoxLayout>

namespace pe {

ToolRail::ToolRail(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("ToolRail"));
    setAttribute(Qt::WA_StyledBackground);

    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, Theme::size(QStringLiteral("size.toolRail.paddingTop")), 0,
                              Theme::size(QStringLiteral("size.toolRail.paddingBottom")));
    grid_ = new QGridLayout;
    grid_->setHorizontalSpacing(Theme::size(QStringLiteral("size.toolRail.columnSpacing")));
    grid_->setVerticalSpacing(Theme::size(QStringLiteral("size.toolRail.rowSpacing")));
    outer->addLayout(grid_);
    outer->addStretch(1);
    outer_ = outer;

    group_ = new QButtonGroup(this);
    group_->setExclusive(true);
    const int buttonSize = Theme::size(QStringLiteral("size.toolRail.button"));
    const int iconSize = Theme::size(QStringLiteral("size.toolRail.icon"));
    for (const ToolInfo& info : railTools()) {
        auto* button = new QToolButton(this);
        button->setObjectName(QStringLiteral("ToolRailButton"));
        button->setCheckable(true);
        button->setFixedSize(buttonSize, buttonSize);
        button->setIconSize(QSize(iconSize, iconSize));
        button->setToolTip(info.tooltip);
        button->setAccessibleName(info.tooltip);
        button->setProperty("tool", int(info.tool));
        group_->addButton(button, int(info.tool));
        buttons_.append(button);
    }
    connect(group_, &QButtonGroup::idClicked, this, [this](int id) { emit toolSelected(Tool(id)); });
    connect(&Theme::instance(), &Theme::changed, this, &ToolRail::refreshIcons);
    refreshIcons();
    setWorkspace(Workspace::Photo);
}

QList<QToolButton*> ToolRail::shown() const {
    QList<QToolButton*> result;
    for (QToolButton* button : buttons_)
        if (toolInWorkspace(Tool(button->property("tool").toInt()), workspace_)) result.append(button);
    return result;
}

void ToolRail::setWorkspace(Workspace workspace) {
    workspace_ = workspace;
    for (QToolButton* button : buttons_) button->setVisible(toolInWorkspace(Tool(button->property("tool").toInt()), workspace));
    columns_ = 0; // Lays the buttons out again.
    layoutButtons(height() > 0 && height() < heightFor(1) ? 2 : 1);
}

void ToolRail::refreshIcons() {
    for (QToolButton* button : buttons_) {
        const int tool = button->property("tool").toInt();
        button->setIcon(Icons::get(iconOverrides_.value(tool, toolInfo(Tool(tool)).icon)));
    }
}

void ToolRail::setToolIcon(Tool tool, Icon icon) {
    if (iconOverrides_.value(int(tool), toolInfo(tool).icon) == icon) return;
    iconOverrides_.insert(int(tool), icon);
    refreshIcons();
}

void ToolRail::setCurrentTool(Tool tool) {
    if (QAbstractButton* button = group_->button(int(tool))) {
        button->setChecked(true);
    } else if (QAbstractButton* checked = group_->checkedButton()) {
        // No tool (A): nothing in the rail stays selected.
        group_->setExclusive(false);
        checked->setChecked(false);
        group_->setExclusive(true);
    }
}

void ToolRail::setPalette(QWidget* palette) {
    palette_ = palette;
    palette->setParent(this);
    outer_->insertSpacing(1, Theme::size(QStringLiteral("size.toolRail.rowSpacing")));
    outer_->insertWidget(2, palette, 0, Qt::AlignHCenter | Qt::AlignTop);
}

int ToolRail::heightFor(int columns) const {
    const int rows = int((shown().size() + columns - 1) / columns);
    const int spacing = Theme::size(QStringLiteral("size.toolRail.rowSpacing"));
    return Theme::size(QStringLiteral("size.toolRail.paddingTop")) + Theme::size(QStringLiteral("size.toolRail.paddingBottom")) +
           rows * Theme::size(QStringLiteral("size.toolRail.button")) + (rows - 1) * spacing +
           (palette_ ? spacing + palette_->sizeHint().height() : 0);
}

void ToolRail::layoutButtons(int columns) {
    if (columns == columns_) return;
    columns_ = columns;
    for (QToolButton* button : buttons_) grid_->removeWidget(button);
    const QList<QToolButton*> visible = shown();
    for (int i = 0; i < visible.size(); ++i) grid_->addWidget(visible[i], i / columns, i % columns, Qt::AlignLeft | Qt::AlignTop);
    setFixedWidth(Theme::size(columns >= 2 ? QStringLiteral("size.toolRail.widthTwoColumns") : QStringLiteral("size.toolRail.width")));
    grid_->setAlignment(Qt::AlignHCenter | Qt::AlignTop);
}

void ToolRail::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    layoutButtons(event->size().height() >= heightFor(1) ? 1 : 2);
}

} // namespace pe
