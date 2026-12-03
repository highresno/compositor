#include "document/Document.h"

#include <cmath>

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

} // namespace pe
