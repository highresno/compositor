#include "ui/LayersPanel.h"

#include "theme/Theme.h"

#include <QLabel>
#include <QVBoxLayout>

namespace pe {

LayersPanel::LayersPanel(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("LayersPanel"));
    setAttribute(Qt::WA_StyledBackground);
    setMinimumWidth(Theme::size(QStringLiteral("size.layersPanel.minWidth")));
    setMaximumWidth(Theme::size(QStringLiteral("size.layersPanel.maxWidth")));

    auto* layout = new QVBoxLayout(this);
    const int padding = Theme::size(QStringLiteral("size.toolHeader.paddingX"));
    layout->setContentsMargins(padding, padding, padding, padding);
    auto* header = new QLabel(tr("Layers"), this);
    header->setObjectName(QStringLiteral("LayersPanelHeader"));
    layout->addWidget(header);
    auto* empty = new QLabel(tr("No layers"), this);
    empty->setObjectName(QStringLiteral("EmptyHint"));
    layout->addWidget(empty);
    layout->addStretch(1);
}

} // namespace pe
