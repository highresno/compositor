#include "ui/ToolHeaderBar.h"

#include "theme/Theme.h"

#include <QHBoxLayout>
#include <QLabel>

namespace pe {

ToolHeaderBar::ToolHeaderBar(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("ToolHeaderBar"));
    setAttribute(Qt::WA_StyledBackground);
    auto* layout = new QHBoxLayout(this);
    const int padding = Theme::size(QStringLiteral("size.toolHeader.paddingX"));
    layout->setContentsMargins(padding, 0, padding, 0);
    layout->setSpacing(Theme::size(QStringLiteral("size.toolHeader.spacing")));
    title_ = new QLabel(this);
    title_->setObjectName(QStringLiteral("ToolHeaderTitle"));
    layout->addWidget(title_);
    layout->addStretch(1);
    setTool(Tool::Idle);
}

void ToolHeaderBar::setTool(Tool tool) {
    title_->setText(toolInfo(tool).title);
}

} // namespace pe
