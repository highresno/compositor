#pragma once

#include "ui/Tools.h"

#include <QWidget>

class QLabel;

namespace pe {

// The bar across the top with the current tool's options (ToolHeaderStyle.swift). Part 1 shows the title only;
// each tool's controls are added as the tools are ported.
class ToolHeaderBar : public QWidget {
    Q_OBJECT
public:
    explicit ToolHeaderBar(QWidget* parent = nullptr);
    void setTool(Tool tool);

private:
    QLabel* title_ = nullptr;
};

} // namespace pe
