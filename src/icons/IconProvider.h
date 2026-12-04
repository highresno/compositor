#pragma once

#include <QIcon>
#include <QString>
#include <memory>

namespace pe {

// Every icon the interface uses, by meaning rather than by any library's name. Widgets ask for these; the
// provider maps them to a library's artwork. Adding an icon: add it here, in iconName(), and in each set's map.json.
enum class Icon {
    ToolMove, ToolMarquee, ToolMarqueeEllipse, ToolLasso, ToolLassoPolygon, ToolWand, ToolCrop, ToolBrush,
    ToolEraser, ToolSpotHealing, ToolCloneStamp, ToolBlur, ToolGradient, ToolShape, ToolType, ToolEyedropper,
    ToolHand, ToolZoom, ToolPen, ToolNode, Paths, ToolPencil, ToolKnife, ToolArtboard, PathUnite, PathSubtract, PathIntersect, PathExclude,
    WorkspacePhoto, WorkspaceVector,
    ZoomIn, ZoomOut, Add, Close, Visible, Hidden, Folder, FolderOpen, Image, Lock, Mask, Adjustment, Delete,
    ChevronDown, ChevronRight, LayerNew, FolderNew, LayerAdjustment, LayerFilter, LayerEffects, Search, FilterList,
    Link, Layers, SmartObject, FilterNone, PenPressure, SwapColors, SelectionExpand, SelectionContract, SelectionFeather,
    AlignLeft, AlignHorizontalCenter, AlignRight, AlignTop, AlignVerticalCenter, AlignBottom, DistributeHorizontalCenters, DistributeVerticalCenters, DistributeHorizontalSpacing, DistributeVerticalSpacing, FlipHorizontal, FlipVertical,
    TargetedAdjustment, Reset, GuideLine, Play, Pause, Print, Warning, Sound, Muted,
    SettingsGeneral, SettingsShortcuts, SettingsUpdates,
    Download, Refresh, Launch, OpenWeb, PullRequest, LocalBuild,
    UpdateNew, UpdateImproved, UpdateFixed, UpdateNotes,
};

// The stable name an Icon has in map.json files ("tool.brush", "zoom.in", ...).
QString iconName(Icon icon);

// Supplies the artwork for icons. Swapping icon library means installing another provider (or another
// SvgIconProvider set), nothing in the widgets changes.
class IconProvider {
public:
    virtual ~IconProvider() = default;
    // The icon tinted for the current theme, with Normal, Disabled and Active modes filled in.
    virtual QIcon icon(Icon icon) const = 0;
    // Called when the theme changes so tinted artwork can be rebuilt.
    virtual void invalidate() {}
};

namespace Icons {
void install(std::unique_ptr<IconProvider> provider);
IconProvider& provider();
inline QIcon get(Icon icon) { return provider().icon(icon); }
} // namespace Icons

} // namespace pe
