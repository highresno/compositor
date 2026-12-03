#pragma once

#include <QWidget>

namespace pe {

// The Layers panel on the right (LayersPanel.swift). Part 1 lays out its frame; the layer list arrives with the
// document model.
class LayersPanel : public QWidget {
    Q_OBJECT
public:
    explicit LayersPanel(QWidget* parent = nullptr);
};

} // namespace pe
