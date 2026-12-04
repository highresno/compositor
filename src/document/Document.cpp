#include "document/Document.h"

#include "document/TransformMath.h"

#include <QHash>

#include <cmath>

#if defined(Q_OS_WIN)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#undef near // windows.h defines near and far for 16-bit pointers.
#undef far
#elif defined(Q_OS_MACOS)
#include <sys/sysctl.h>
#else
#include <unistd.h>
#endif

namespace pe {

QString samplingName(Sampling sampling) {
    switch (sampling) {
    case Sampling::Nearest: return QStringLiteral("Nearest");
    case Sampling::Smooth: return QStringLiteral("Smooth");
    case Sampling::High: return QStringLiteral("High quality");
    }
    return {};
}

std::optional<Sampling> samplingFromName(const QString& name) {
    if (name == QLatin1String("Nearest")) return Sampling::Nearest;
    if (name == QLatin1String("Smooth")) return Sampling::Smooth;
    if (name == QLatin1String("High quality")) return Sampling::High;
    return std::nullopt;
}

bool LayerTransform::isValid() const {
    const double values[] = {origin.x(), origin.y(), size.width(), size.height(), rotation};
    for (const double v : values)
        if (!std::isfinite(v)) return false;
    return size.width() >= 1 && size.width() <= 300000 && size.height() >= 1 && size.height() <= 300000 &&
           std::abs(origin.x()) <= 1000000 && std::abs(origin.y()) <= 1000000;
}

int Document::indexOf(const QUuid& layerID) const {
    for (int i = 0; i < layers.size(); ++i)
        if (layers[i].id == layerID) return i;
    return -1;
}

const Layer* Document::layer(const QUuid& layerID) const {
    const int i = indexOf(layerID);
    return i < 0 ? nullptr : &layers[i];
}

Layer* Document::layer(const QUuid& layerID) {
    const int i = indexOf(layerID);
    return i < 0 ? nullptr : &layers[i];
}

QList<int> Document::childIndexes(const QUuid& parentID) const {
    QList<int> result;
    for (int i = 0; i < layers.size(); ++i)
        if (layers[i].parentID == parentID) result.append(i);
    return result;
}

bool Document::isEffectivelyVisible(const Layer& start) const {
    const Layer* current = &start;
    for (int depth = 0; current && depth <= DocumentLimits::maxGroupDepth + 1; ++depth) {
        if (!current->visible) return false;
        if (current->parentID.isNull()) return true;
        current = layer(current->parentID);
    }
    return true;
}

QSet<QUuid> Document::descendantIDs(const QUuid& folderID) const {
    QSet<QUuid> result;
    QList<QUuid> pending{folderID};
    while (!pending.isEmpty()) {
        const QUuid parent = pending.takeLast();
        for (const Layer& child : layers)
            if (!child.parentID.isNull() && child.parentID == parent && !result.contains(child.id)) {
                result.insert(child.id);
                pending.append(child.id);
            }
    }
    return result;
}

QList<LayerEntry> layerEntries(const Document& document, bool topFirst, const QSet<QUuid>& collapsed) {
    QHash<QUuid, QList<int>> children;
    for (int i = 0; i < document.layers.size(); ++i) children[document.layers[i].parentID].append(i);
    QList<LayerEntry> result;
    const auto visit = [&](auto&& self, const QUuid& parent, int depth, bool visible) -> void {
        if (depth > DocumentLimits::maxGroupDepth) return;
        const QList<int> siblings = children.value(parent);
        // Bottom up: a layer clipped to one below it that doesn't show is hidden too.
        QSet<QUuid> shown, below;
        for (int i : siblings) {
            const Layer& layer = document.layers[i];
            const bool baseHidden = !layer.maskSourceID.isNull() && below.contains(layer.maskSourceID) && !shown.contains(layer.maskSourceID);
            if (visible && layer.visible && !baseHidden) shown.insert(layer.id);
            below.insert(layer.id);
        }
        for (int k = 0; k < siblings.size(); ++k) {
            const int i = siblings[topFirst ? siblings.size() - 1 - k : k];
            const Layer& layer = document.layers[i];
            const bool effective = shown.contains(layer.id);
            result.append(LayerEntry{i, depth, effective});
            if (layer.isGroup && !collapsed.contains(layer.id)) self(self, layer.id, depth + 1, effective);
        }
    };
    visit(visit, QUuid(), 0, true);
    return result;
}

bool samePlacement(const LayerTransform& a, const LayerTransform& b) {
    const auto near = [](double x, double y) { return std::abs(x - y) <= 0.01; };
    return near(a.origin.x(), b.origin.x()) && near(a.origin.y(), b.origin.y()) && near(a.size.width(), b.size.width()) &&
           near(a.size.height(), b.size.height()) && near(a.rotation, b.rotation) && a.flipX == b.flipX && a.flipY == b.flipY;
}

std::optional<LayerTransform> maskPlacementFollowing(const LayerMask& mask, const LayerTransform& before, const LayerTransform& after) {
    // A uniform mask looks the same wherever it sits.
    if (mask.pixels.width() <= 1 && mask.pixels.height() <= 1) return std::nullopt;
    std::optional<LayerTransform> moved;
    if (mask.linked) {
        if (mask.placement) moved = TransformMath::following(*mask.placement, before, after);
    } else {
        moved = mask.placement.value_or(before);
    }
    if (moved && samePlacement(*moved, after)) return std::nullopt;
    return moved;
}

void moveLayer(Layer& layer, const LayerTransform& to) {
    if (layer.mask) layer.mask->placement = maskPlacementFollowing(*layer.mask, layer.transform, to);
    layer.transform = to;
}

const LayerTransform& maskTransform(const Layer& layer) {
    return layer.mask && layer.mask->placement ? *layer.mask->placement : layer.transform;
}

int maskBackground(const QImage& pixels) {
    const QImage gray = pixels.convertToFormat(QImage::Format_Grayscale8);
    qint64 total = 0, count = 0;
    for (int y = 0; y < gray.height(); ++y) {
        const uchar* row = gray.constScanLine(y);
        const int step = (y == 0 || y == gray.height() - 1) ? 1 : std::max(1, gray.width() - 1);
        for (int x = 0; x < gray.width(); x += step) {
            total += row[x];
            ++count;
        }
    }
    return count == 0 || total * 2 >= count * 255 ? 255 : 0;
}

namespace DocumentLimits {

namespace {

qint64 physicalMemory() {
#if defined(Q_OS_WIN)
    MEMORYSTATUSEX status{};
    status.dwLength = sizeof(status);
    return GlobalMemoryStatusEx(&status) ? qint64(status.ullTotalPhys) : 0;
#elif defined(Q_OS_MACOS)
    quint64 bytes = 0;
    size_t length = sizeof(bytes);
    return sysctlbyname("hw.memsize", &bytes, &length, nullptr, 0) == 0 ? qint64(bytes) : 0;
#else
    const long pages = sysconf(_SC_PHYS_PAGES), size = sysconf(_SC_PAGE_SIZE);
    return pages > 0 && size > 0 ? qint64(pages) * size : 0;
#endif
}

} // namespace

qint64 documentPixelBudget() {
    static const qint64 budget = std::min<qint64>(800000000, std::max<qint64>(maxSurfacePixels, physicalMemory() / 16));
    return budget;
}

qint64 usedPixels(const Document& document) {
    qint64 used = 0;
    for (const Layer& layer : document.layers) {
        used += qint64(layer.image.width()) * layer.image.height();
        if (layer.mask) used += qint64(layer.mask->pixels.width()) * layer.mask->pixels.height();
    }
    return used;
}

qint64 remainingPixels(const Document* document) {
    return std::max<qint64>(0, documentPixelBudget() - (document ? usedPixels(*document) : 0));
}

} // namespace DocumentLimits

} // namespace pe
