#pragma once

#include "document/Adjustments.h"

#include <QJsonObject>
#include <optional>

// An adjustment layer's `adjustment` record in a project's manifest, as the original's LayerAdjustment encodes it
// (LayerAdjustment.swift; docs/project-format.md, version 7): `kind` and every kind's settings, each optional and
// defaulting to no change.
namespace pe::AdjustmentJson {

// The kind's manifest name ("Hue/Saturation", "Black & White" …) and back. Kinds this port can't draw yet read as none.
QString kindName(AdjustmentKind kind);
std::optional<AdjustmentKind> kindNamed(const QString& name);

// The settings in a record; none when its kind isn't one of the image adjustments or a value is out of range.
std::optional<AdjustmentSettings> decode(const QJsonObject& record);
// `settings` written over `record`, keeping the fields it doesn't model (another kind's, the filters').
QJsonObject encode(const AdjustmentSettings& settings, QJsonObject record = {});

} // namespace pe::AdjustmentJson
