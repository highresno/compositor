#include "icons/IconProvider.h"

namespace pe {

QString iconName(Icon icon) {
    switch (icon) {
    case Icon::ToolMove: return QStringLiteral("tool.move");
    case Icon::ToolMarquee: return QStringLiteral("tool.marquee");
    case Icon::ToolMarqueeEllipse: return QStringLiteral("tool.marquee.ellipse");
    case Icon::ToolLasso: return QStringLiteral("tool.lasso");
    case Icon::ToolLassoPolygon: return QStringLiteral("tool.lasso.polygon");
    case Icon::ToolWand: return QStringLiteral("tool.wand");
    case Icon::ToolCrop: return QStringLiteral("tool.crop");
    case Icon::ToolBrush: return QStringLiteral("tool.brush");
    case Icon::ToolEraser: return QStringLiteral("tool.eraser");
    case Icon::ToolSpotHealing: return QStringLiteral("tool.spotHealing");
    case Icon::ToolCloneStamp: return QStringLiteral("tool.cloneStamp");
    case Icon::ToolBlur: return QStringLiteral("tool.blur");
    case Icon::ToolGradient: return QStringLiteral("tool.gradient");
    case Icon::ToolShape: return QStringLiteral("tool.shape");
    case Icon::ToolType: return QStringLiteral("tool.type");
    case Icon::ToolEyedropper: return QStringLiteral("tool.eyedropper");
    case Icon::ToolHand: return QStringLiteral("tool.hand");
    case Icon::ToolZoom: return QStringLiteral("tool.zoom");
    case Icon::ToolPen: return QStringLiteral("tool.pen");
    case Icon::ToolNode: return QStringLiteral("tool.node");
    case Icon::Paths: return QStringLiteral("paths");
    case Icon::ToolPencil: return QStringLiteral("tool.pencil");
    case Icon::ToolKnife: return QStringLiteral("tool.knife");
    case Icon::ToolArtboard: return QStringLiteral("tool.artboard");
    case Icon::PathUnite: return QStringLiteral("path.unite");
    case Icon::PathSubtract: return QStringLiteral("path.subtract");
    case Icon::PathIntersect: return QStringLiteral("path.intersect");
    case Icon::PathExclude: return QStringLiteral("path.exclude");
    case Icon::WorkspacePhoto: return QStringLiteral("workspace.photo");
    case Icon::WorkspaceVector: return QStringLiteral("workspace.vector");
    case Icon::ZoomIn: return QStringLiteral("zoom.in");
    case Icon::ZoomOut: return QStringLiteral("zoom.out");
    case Icon::Add: return QStringLiteral("add");
    case Icon::Close: return QStringLiteral("close");
    case Icon::Visible: return QStringLiteral("visible");
    case Icon::Hidden: return QStringLiteral("hidden");
    case Icon::Folder: return QStringLiteral("folder");
    case Icon::FolderOpen: return QStringLiteral("folder.open");
    case Icon::Image: return QStringLiteral("image");
    case Icon::Lock: return QStringLiteral("lock");
    case Icon::Mask: return QStringLiteral("mask");
    case Icon::Adjustment: return QStringLiteral("adjustment");
    case Icon::Delete: return QStringLiteral("delete");
    case Icon::ChevronDown: return QStringLiteral("chevron.down");
    case Icon::ChevronRight: return QStringLiteral("chevron.right");
    case Icon::LayerNew: return QStringLiteral("layer.new");
    case Icon::FolderNew: return QStringLiteral("folder.new");
    case Icon::LayerAdjustment: return QStringLiteral("layer.adjustment");
    case Icon::LayerFilter: return QStringLiteral("layer.filter");
    case Icon::LayerEffects: return QStringLiteral("layer.effects");
    case Icon::Search: return QStringLiteral("search");
    case Icon::FilterList: return QStringLiteral("filter.list");
    case Icon::Link: return QStringLiteral("link");
    case Icon::Layers: return QStringLiteral("layers");
    case Icon::SmartObject: return QStringLiteral("layer.smartObject");
    case Icon::FilterNone: return QStringLiteral("filter.none");
    case Icon::PenPressure: return QStringLiteral("pen.pressure");
    case Icon::SwapColors: return QStringLiteral("colors.swap");
    case Icon::SelectionExpand: return QStringLiteral("selection.expand");
    case Icon::SelectionContract: return QStringLiteral("selection.contract");
    case Icon::SelectionFeather: return QStringLiteral("selection.feather");
    case Icon::AlignLeft: return QStringLiteral("align.left");
    case Icon::AlignHorizontalCenter: return QStringLiteral("align.horizontalCenter");
    case Icon::AlignRight: return QStringLiteral("align.right");
    case Icon::AlignTop: return QStringLiteral("align.top");
    case Icon::AlignVerticalCenter: return QStringLiteral("align.verticalCenter");
    case Icon::AlignBottom: return QStringLiteral("align.bottom");
    case Icon::DistributeHorizontalCenters: return QStringLiteral("distribute.horizontalCenters");
    case Icon::DistributeVerticalCenters: return QStringLiteral("distribute.verticalCenters");
    case Icon::DistributeHorizontalSpacing: return QStringLiteral("distribute.horizontalSpacing");
    case Icon::DistributeVerticalSpacing: return QStringLiteral("distribute.verticalSpacing");
    case Icon::FlipHorizontal: return QStringLiteral("flip.horizontal");
    case Icon::FlipVertical: return QStringLiteral("flip.vertical");
    case Icon::TargetedAdjustment: return QStringLiteral("adjust.targeted");
    case Icon::Reset: return QStringLiteral("adjust.reset");
    case Icon::GuideLine: return QStringLiteral("adjust.guideLine");
    case Icon::Play: return QStringLiteral("media.play");
    case Icon::Pause: return QStringLiteral("media.pause");
    case Icon::Print: return QStringLiteral("proof.print");
    case Icon::Warning: return QStringLiteral("proof.warning");
    case Icon::Sound: return QStringLiteral("media.sound");
    case Icon::Muted: return QStringLiteral("media.muted");
    case Icon::SettingsGeneral: return QStringLiteral("settings.general");
    case Icon::SettingsShortcuts: return QStringLiteral("settings.shortcuts");
    case Icon::SettingsUpdates: return QStringLiteral("settings.updates");
    case Icon::Download: return QStringLiteral("launcher.download");
    case Icon::Refresh: return QStringLiteral("launcher.refresh");
    case Icon::Launch: return QStringLiteral("launcher.launch");
    case Icon::OpenWeb: return QStringLiteral("launcher.web");
    case Icon::PullRequest: return QStringLiteral("launcher.pullRequest");
    case Icon::LocalBuild: return QStringLiteral("launcher.localBuild");
    case Icon::UpdateNew: return QStringLiteral("update.new");
    case Icon::UpdateImproved: return QStringLiteral("update.improved");
    case Icon::UpdateFixed: return QStringLiteral("update.fixed");
    case Icon::UpdateNotes: return QStringLiteral("update.notes");
    }
    return {};
}

namespace {
std::unique_ptr<IconProvider>& slot() {
    static std::unique_ptr<IconProvider> provider;
    return provider;
}

// Used until a provider is installed, so a missing setup shows blank buttons instead of crashing.
class EmptyProvider final : public IconProvider {
public:
    QIcon icon(Icon) const override { return {}; }
};
} // namespace

namespace Icons {

void install(std::unique_ptr<IconProvider> provider) { slot() = std::move(provider); }

IconProvider& provider() {
    if (!slot()) slot() = std::make_unique<EmptyProvider>();
    return *slot();
}

} // namespace Icons
} // namespace pe
