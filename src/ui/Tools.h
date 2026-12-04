#pragma once

#include "icons/IconProvider.h"

#include <QKeySequence>
#include <QList>
#include <QString>

namespace pe {

// The tools in the rail, in the original's order (EditorSession.swift, NavigationTool).
enum class Tool {
    Move, Marquee, Lasso, Wand, Crop, Brush, SpotHealing, CloneStamp, Blur, Gradient, Shape, Pen, Node, Pencil, Knife, Artboard, Type, Eyedropper,
    Hand, Zoom,
    Idle, // No tool (A): nothing selected, canvas clicks do nothing.
};

// Two workspaces on one document, as Affinity's personas: Photo, everything for pixels (with the Pen and Node, as in
// Photoshop); Vector, the tools for drawing and editing paths, with the Appearance panel.
enum class Workspace { Photo, Vector };
bool toolInWorkspace(Tool tool, Workspace workspace);
QString workspaceName(Workspace workspace);

struct ToolInfo {
    Tool tool;
    Icon icon;
    QString title;   // Shown in the tool header.
    QString tooltip; // With its key, as in the original's rail.
    QKeySequence shortcut;
    QString hint;    // The status bar's help line.
};

const QList<ToolInfo>& railTools();
const ToolInfo& toolInfo(Tool tool);

} // namespace pe
