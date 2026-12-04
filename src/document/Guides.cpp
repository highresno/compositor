// Guides, the layout grid and View › Snap To (Guides.swift).

#include "document/Guides.h"

#include "document/EditorSession.h"
#include "document/TransformMath.h"

#include <algorithm>
#include <cmath>

namespace pe {

LayoutGrid::LayoutGrid(int spacing, int subdivisions)
    : spacing_(std::clamp(spacing, minSpacing, maxSpacing)),
      subdivisions_(std::min({std::max(subdivisions, minSubdivisions), maxSubdivisions, std::clamp(spacing, minSpacing, maxSpacing)})) {}

QList<double> LayoutGrid::lines(double length) const {
    if (length < 0) return {0};
    const int count = int(std::floor(length / step() + 0.001));
    QList<double> result;
    result.reserve(count + 1);
    for (int i = 0; i <= count; ++i) result.append(std::round(i * step()));
    return result;
}

bool LayoutGrid::isMajor(double value) const { return std::abs(std::fmod(std::round(value), double(spacing_))) < 0.001; }

QStringList GridAppearance::presetNames() {
    return {QStringLiteral("Light Gray"), QStringLiteral("Light Blue"), QStringLiteral("Light Red"), QStringLiteral("Green"),
            QStringLiteral("Medium Blue"), QStringLiteral("Yellow"), QStringLiteral("Magenta"), QStringLiteral("Cyan"),
            QStringLiteral("Black"), QStringLiteral("Custom")};
}

QStringList GridAppearance::styleNames() {
    return {QStringLiteral("Lines"), QStringLiteral("Dashed Lines"), QStringLiteral("Dots")};
}

std::optional<QColor> GridAppearance::presetColor(Preset preset) {
    switch (preset) {
    case Preset::LightGray: return QColor::fromRgbF(0.7f, 0.7f, 0.7f);
    case Preset::LightBlue: return QColor::fromRgbF(0.29f, 0.78f, 1);
    case Preset::LightRed: return QColor::fromRgbF(1, 0.4f, 0.4f);
    case Preset::Green: return QColor::fromRgbF(0.25f, 0.8f, 0.25f);
    case Preset::MediumBlue: return QColor::fromRgbF(0.2f, 0.4f, 1);
    case Preset::Yellow: return QColor::fromRgbF(1, 1, 0);
    case Preset::Magenta: return QColor::fromRgbF(1, 0, 1);
    case Preset::Cyan: return QColor::fromRgbF(0, 1, 1);
    case Preset::Black: return QColor(Qt::black);
    case Preset::Custom: return std::nullopt;
    }
    return std::nullopt;
}

QColor GridAppearance::color() const { return presetColor(preset).value_or(customColor); }

double GridAppearance::majorAlpha() const { return std::clamp(opacity, minOpacity, maxOpacity) / 100.0; }

QList<double> GridAppearance::dashes() const {
    switch (style) {
    case Style::Lines: return {};
    case Style::DashedLines: return {4, 3};
    case Style::Dots: return {1, 2};
    }
    return {};
}

// MARK: - EditorSession: guides

std::optional<std::pair<LayoutGrid, GridAppearance>> EditorSession::visibleGrid() const {
    if (gridPreview_) return gridPreview_;
    if (showsGrid_) return std::pair{layoutGrid_, gridAppearance_};
    return std::nullopt;
}

void EditorSession::setViewOption(ViewOption option, bool on) {
    switch (option) {
    case ViewOption::Grid: showsGrid_ = on; break;
    case ViewOption::Guides: showsGuides_ = on; break;
    case ViewOption::Rulers: showsRulers_ = on; break;
    case ViewOption::Snap:
        snappingEnabled = on;
        if (!on) clearSnapGuides();
        break;
    case ViewOption::SnapToGuides: snapToGuides_ = on; break;
    case ViewOption::SnapToGrid: snapToGrid_ = on; break;
    case ViewOption::SnapToLayers: snapToLayers_ = on; break;
    case ViewOption::SnapToDocumentBounds: snapToDocumentBounds_ = on; break;
    case ViewOption::LockGuides: locksGuides_ = on; break;
    case ViewOption::TransformControls: showsTransformControls_ = on; break;
    case ViewOption::Distances:
        showsDistances_ = on;
        if (!on) setDistanceLines({});
        break;
    }
    emit viewOptionsChanged();
}

void EditorSession::setProofsColors(bool on) {
    if (on && !proofProfile_) proofProfile_ = Cmyk::chosen();
    proofsColors_ = on;
    emit viewOptionsChanged();
}

void EditorSession::setShowsGamutWarning(bool on) {
    if (on && !proofProfile_) proofProfile_ = Cmyk::chosen();
    showsGamutWarning_ = on;
    emit viewOptionsChanged();
}

void EditorSession::setProofProfile(const std::optional<CmykProfile>& profile) {
    proofProfile_ = profile;
    Cmyk::setChosen(profile);
    emit viewOptionsChanged();
}

QByteArray EditorSession::proofLookup() const {
    if ((!proofsColors_ && !showsGamutWarning_) || !proofProfile_) return {};
    const auto lookups = Cmyk::proofLookups(*proofProfile_);
    if (!lookups) return {};
    return proofsColors_ ? showsGamutWarning_ ? lookups->warning : lookups->proof : lookups->marked;
}

bool EditorSession::viewOption(ViewOption option) const {
    switch (option) {
    case ViewOption::Grid: return showsGrid_;
    case ViewOption::Guides: return showsGuides_;
    case ViewOption::Rulers: return showsRulers_;
    case ViewOption::Snap: return snappingEnabled;
    case ViewOption::SnapToGuides: return snapToGuides_;
    case ViewOption::SnapToGrid: return snapToGrid_;
    case ViewOption::SnapToLayers: return snapToLayers_;
    case ViewOption::SnapToDocumentBounds: return snapToDocumentBounds_;
    case ViewOption::LockGuides: return locksGuides_;
    case ViewOption::Distances: return showsDistances_;
    case ViewOption::TransformControls: return showsTransformControls_;
    }
    return false;
}

bool EditorSession::showsSelectionEdges() const {
    const auto& current = selection();
    return !current || !hiddenSelectionEdges_ || !(*hiddenSelectionEdges_ == *current);
}

void EditorSession::setShowsExtras(bool on) {
    hiddenSelectionEdges_.reset();
    if (!on && selection()) hiddenSelectionEdges_ = *selection();
    extrasHideGuides_ = !on;
    emit viewOptionsChanged();
}

void EditorSession::setLayoutGrid(const LayoutGrid& grid, const GridAppearance& appearance) {
    layoutGrid_ = grid;
    gridAppearance_ = appearance;
    emit viewOptionsChanged();
}

void EditorSession::previewGrid(std::optional<std::pair<LayoutGrid, GridAppearance>> preview) {
    gridPreview_ = std::move(preview);
    emit viewOptionsChanged();
}

bool EditorSession::canClearGuides() const { return document_ && !document_->guides.isEmpty() && canEditGuides(); }

bool EditorSession::canEditGuides() const { return document_.has_value() && !locksGuides_ && !brush_; }

QList<Guide> EditorSession::displayedGuides() const {
    QList<Guide> guides = document_ ? document_->guides : QList<Guide>{};
    if (!guideDrag_) return guides;
    const Guide current{guideDrag_->id, guideDrag_->axis, guideDrag_->position};
    const auto it = std::find_if(guides.begin(), guides.end(), [&](const Guide& g) { return g.id == guideDrag_->id; });
    if (it != guides.end()) *it = current;
    else if (guideDrag_->isNew) guides.append(current);
    return guides;
}

void EditorSession::beginGuideCreation(Qt::Orientation axis, double position, double tolerance) {
    if (!canEditGuides()) return;
    if (!showsGuides_) {
        showsGuides_ = true;
        emit viewOptionsChanged();
    }
    guideDrag_ = GuideDrag{QUuid::createUuid(), axis, snappedGuidePosition(position, axis, {}, tolerance), true, std::nullopt};
    emit overlayChanged();
}

void EditorSession::beginGuideMove(const Guide& guide) {
    if (!canEditGuides()) return;
    guideDrag_ = GuideDrag{guide.id, guide.axis, guide.position, false, guide.position};
    emit overlayChanged();
}

void EditorSession::moveGuideDrag(double position, double tolerance) {
    if (!guideDrag_) return;
    guideDrag_->position = snappedGuidePosition(position, guideDrag_->axis, guideDrag_->id, tolerance);
    emit overlayChanged();
}

void EditorSession::finishGuideDrag(bool remove) {
    if (!guideDrag_) return;
    const GuideDrag drag = *guideDrag_;
    guideDrag_.reset();
    const QUuid id = drag.id;
    if (remove) {
        // Let go over a ruler: a new guide is never made, a moved one is deleted.
        if (!drag.isNew)
            edit(QStringLiteral("Delete Guide"), [&](Document& doc) {
                doc.guides.removeIf([&](const Guide& g) { return g.id == id; });
            });
    } else if (drag.isNew) {
        if (document_ && document_->guides.size() < DocumentLimits::maxGuides)
            edit(QStringLiteral("New Guide"), [&](Document& doc) { doc.guides.append(Guide{id, drag.axis, drag.position}); });
    } else if (drag.original != drag.position) {
        edit(QStringLiteral("Move Guide"), [&](Document& doc) {
            for (Guide& g : doc.guides)
                if (g.id == id) g.position = drag.position;
        });
    }
    emit overlayChanged();
}

void EditorSession::cancelGuideDrag() {
    if (!guideDrag_) return;
    guideDrag_.reset();
    emit overlayChanged();
}

void EditorSession::clearGuides() {
    if (!canClearGuides()) return;
    edit(QStringLiteral("Clear Guides"), [](Document& doc) { doc.guides.clear(); });
}

void EditorSession::addGuide(Qt::Orientation axis, double position) {
    if (!canEditGuides() || document_->guides.size() >= DocumentLimits::maxGuides) return;
    if (!showsGuides_) {
        showsGuides_ = true;
        emit viewOptionsChanged();
    }
    edit(QStringLiteral("New Guide"), [&](Document& doc) { doc.guides.append(Guide{QUuid::createUuid(), axis, position}); });
}

void EditorSession::alignmentSnapTargets(const QSet<QUuid>& moving, bool includeCenters, QList<double>& xs, QList<double>& ys) const {
    xs.clear();
    ys.clear();
    if (!snappingEnabled || !document_) return;
    if (snapToDocumentBounds_ || snapToLayers_) {
        QList<double> layerXs, layerYs;
        TransformMath::snapTargets(*document_, moving, layerXs, layerYs, includeCenters);
        // The canvas's own lines come first; the rest are the layers'.
        const int canvasCount = includeCenters ? 3 : 2;
        for (qsizetype i = 0; i < layerXs.size(); ++i)
            if (i < canvasCount ? snapToDocumentBounds_ : snapToLayers_) xs.append(layerXs[i]);
        for (qsizetype i = 0; i < layerYs.size(); ++i)
            if (i < canvasCount ? snapToDocumentBounds_ : snapToLayers_) ys.append(layerYs[i]);
    }
    // Hidden extras do not snap, matching Photoshop.
    if (snapToGrid_)
        if (const auto grid = visibleGrid()) {
            xs += grid->first.lines(document_->width);
            ys += grid->first.lines(document_->height);
        }
    if (snapToGuides_ && showsGuides_)
        for (const Guide& guide : displayedGuides()) (guide.axis == Qt::Vertical ? xs : ys).append(guide.position);
}

double EditorSession::snappedGuidePosition(double position, Qt::Orientation axis, const QUuid& excluding, double tolerance) const {
    if (!snappingEnabled || !document_) return position;
    const double length = axis == Qt::Vertical ? document_->width : document_->height;
    QList<double> targets;
    if (snapToGrid_)
        if (const auto grid = visibleGrid()) targets += grid->first.lines(length);
    if (snapToGuides_ && showsGuides_)
        for (const Guide& guide : displayedGuides())
            if (guide.axis == axis && guide.id != excluding) targets.append(guide.position);
    if (snapToDocumentBounds_) targets << 0 << length / 2 << length;
    if (snapToLayers_) {
        QList<double> xs, ys;
        TransformMath::snapTargets(*document_, {}, xs, ys, true);
        const QList<double>& lines = axis == Qt::Vertical ? xs : ys;
        targets += lines.mid(3);
    }
    std::optional<double> best;
    for (double target : targets) {
        if (std::abs(target - position) > tolerance) continue;
        if (best && std::abs(*best - position) <= std::abs(target - position)) continue;
        best = target;
    }
    return best.value_or(position);
}

} // namespace pe
