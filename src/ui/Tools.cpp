#include "ui/Tools.h"

namespace pe {

// Labels and hints follow the original, with Ctrl for Cmd and Alt for Option.
const QList<ToolInfo>& railTools() {
    static const QList<ToolInfo> tools = {
        {Tool::Move, Icon::ToolMove, QStringLiteral("Transform"), QStringLiteral("Move / Transform (V)"), QKeySequence(Qt::Key_V),
         QStringLiteral("Drag to move · Handles to resize · Circle to rotate · 1–0 layer opacity · Space to pan")},
        {Tool::Marquee, Icon::ToolMarquee, QStringLiteral("Marquee"), QStringLiteral("Marquee (M)"), QKeySequence(Qt::Key_M),
         QStringLiteral("Drag a rectangle · Shift add · Alt subtract · Shift again mid-drag square · Drag inside to move · Ctrl-drag moves pixels · Delete clears · Ctrl+D deselect")},
        {Tool::Lasso, Icon::ToolLasso, QStringLiteral("Lasso"), QStringLiteral("Lasso (L)"), QKeySequence(Qt::Key_L),
         QStringLiteral("Drag to select · Drag inside to move · Shift add · Alt subtract · Delete clears · Alt+Backspace/Ctrl+Backspace fill · Ctrl+D deselect")},
        {Tool::Wand, Icon::ToolWand, QStringLiteral("Magic"), QStringLiteral("Magic (W) · Tab switches Wand and Object"), QKeySequence(Qt::Key_W),
         QStringLiteral("Click to select similar colors · Tab for Object · Shift add · Alt subtract · Drag inside to move · Ctrl-drag moves pixels · Delete clears · Ctrl+D deselect")},
        {Tool::Crop, Icon::ToolCrop, QStringLiteral("Crop"), QStringLiteral("Crop (C)"), QKeySequence(Qt::Key_C),
         QStringLiteral("Drag to crop · Enter apply · Escape cancel · Space to pan")},
        {Tool::Brush, Icon::ToolBrush, QStringLiteral("Brush"), QStringLiteral("Brush (B) · Eraser (E)"), QKeySequence(Qt::Key_B),
         QStringLiteral("Drag to paint · [ ] size · Shift-[ ] hardness · 1–0 opacity · Escape cancel · Space to pan")},
        {Tool::SpotHealing, Icon::ToolSpotHealing, QStringLiteral("Spot Healing"), QStringLiteral("Spot Healing Brush (J)"), QKeySequence(Qt::Key_J),
         QStringLiteral("Drag over blemishes to heal · [ ] size · Shift-[ ] hardness · Escape cancel · Space to pan")},
        {Tool::CloneStamp, Icon::ToolCloneStamp, QStringLiteral("Clone Stamp"), QStringLiteral("Clone Stamp (S) · Alt-click sets the source"), QKeySequence(Qt::Key_S),
         QStringLiteral("Alt-click to set the source · Drag to clone · [ ] size · Shift-[ ] hardness · 1–0 opacity · Space to pan")},
        {Tool::Blur, Icon::ToolBlur, QStringLiteral("Smear"), QStringLiteral("Smear (R)"), QKeySequence(Qt::Key_R),
         QStringLiteral("Drag to soften · [ ] size · Shift-[ ] hardness · 1–0 strength · Space to pan")},
        {Tool::Gradient, Icon::ToolGradient, QStringLiteral("Gradient"), QStringLiteral("Gradient (G)"), QKeySequence(Qt::Key_G),
         QStringLiteral("Drag to draw · Drag ends to adjust · Shift 45° · 1–0 opacity · Enter apply · Escape cancel")},
        {Tool::Shape, Icon::ToolShape, QStringLiteral("Shape"), QStringLiteral("Shape (U) · Shift-U switches Rectangle/Ellipse"), QKeySequence(Qt::Key_U),
         QStringLiteral("Drag to draw a shape on a new layer · Shift square · Alt from center · Shift-U or Tab for the next shape · Escape cancel · Space to pan")},
        {Tool::Pen, Icon::ToolPen, QStringLiteral("Pen"), QStringLiteral("Pen (P)"), QKeySequence(Qt::Key_P),
         QStringLiteral("Click for corners · Drag for curves · Alt-drag breaks the handle · Shift 45° · Click the first point to close · Enter finish · Escape cancel")},
        {Tool::Node, Icon::ToolNode, QStringLiteral("Node"), QStringLiteral("Node (A)"), QKeySequence(Qt::Key_A),
         QStringLiteral("Click a path to edit · Drag points and handles · Shift add to selection · Double-click a segment to add a point · Alt-click a point for corner or curve · Delete removes points")},
        {Tool::Pencil, Icon::ToolPencil, QStringLiteral("Pencil"), QStringLiteral("Pencil (N)"), QKeySequence(Qt::Key_N),
         QStringLiteral("Drag to draw a smooth path · End where you started to close it · Escape cancel · Space to pan")},
        {Tool::Knife, Icon::ToolKnife, QStringLiteral("Knife"), QStringLiteral("Knife (K)"), QKeySequence(Qt::Key_K),
         QStringLiteral("Drag a line across the selected path to cut it in two · Shift 45° · Escape cancel")},
        {Tool::Artboard, Icon::ToolArtboard, QStringLiteral("Artboard"), QStringLiteral("Artboard (O)"), QKeySequence(Qt::Key_O),
         QStringLiteral("Drag to make an artboard (layers inside it move in) · Drag one to move it with its content · Drag its edges to resize · Escape cancel")},
        {Tool::Type, Icon::ToolType, QStringLiteral("Type"), QStringLiteral("Type (T)"), QKeySequence(Qt::Key_T),
         QStringLiteral("Drag a text box · Click text to edit · Drag box handles to resize · Ctrl+Enter finish · Escape cancel")},
        {Tool::Eyedropper, Icon::ToolEyedropper, QStringLiteral("Eyedropper"), QStringLiteral("Eyedropper (I)"), QKeySequence(Qt::Key_I),
         QStringLiteral("Click to pick a color")},
        {Tool::Hand, Icon::ToolHand, QStringLiteral("Hand"), QStringLiteral("Hand (H)"), QKeySequence(Qt::Key_H),
         QStringLiteral("Drag to pan · Pinch to zoom")},
        {Tool::Zoom, Icon::ToolZoom, QStringLiteral("Zoom"), QStringLiteral("Zoom (Z)"), QKeySequence(Qt::Key_Z),
         QStringLiteral("Click to zoom in · Alt-click to zoom out · Drag right or left to zoom smoothly · Space to pan")},
    };
    return tools;
}

bool toolInWorkspace(Tool tool, Workspace workspace) {
    switch (tool) {
    case Tool::Move: case Tool::Pen: case Tool::Node: case Tool::Shape: case Tool::Type: case Tool::Eyedropper:
    case Tool::Hand: case Tool::Zoom: case Tool::Idle:
        return true;
    case Tool::Pencil: case Tool::Knife: case Tool::Artboard:
        return workspace == Workspace::Vector;
    default:
        return workspace == Workspace::Photo;
    }
}

QString workspaceName(Workspace workspace) {
    return workspace == Workspace::Vector ? QStringLiteral("Vector") : QStringLiteral("Photo");
}

const ToolInfo& toolInfo(Tool tool) {
    static const ToolInfo idle{Tool::Idle, Icon::ToolMove, QStringLiteral("Select a tool"), QString(), QKeySequence(),
                               QStringLiteral("No tool selected · Press a tool's key to pick one · Space to pan")};
    for (const ToolInfo& info : railTools())
        if (info.tool == tool) return info;
    return idle;
}

} // namespace pe
