#pragma once

#include "document/Cmyk.h"
#include "document/Document.h"

#include <QList>
#include <QString>

namespace pe {

// Photoshop PSD and PSB files brought in as layers (PSDReader.swift, PSDDocumentBuilder.swift): 8-bit RGB, with
// folders, masks, blend modes, opacity, visibility and clipping kept editable. Type, shapes, smart objects and other
// vectors come in as the pixels Photoshop stored for them; adjustment layers and layer effects are left out. Each such
// change is listed in a conversion report, shown before anything is applied.
namespace PsdImport {

struct Conversion {
    QString layerName;
    QString message;
};

struct Board {
    QString name;      // The artboard's name, or the file's for a file without artboards.
    Document document; // Its own canvas and layers.
};

struct Result {
    QList<Board> boards; // One, or one per artboard.
    bool artboards = false;
    QList<Conversion> conversions;
    // A CMYK file's profile, which its colors came in through: proofing and CMYK export go back to it.
    std::optional<CmykProfile> cmykProfile;
    QString error; // Empty on success.
};

bool matches(const QString& path);
Result read(const QString& path, qint64 remainingPixels);
// The same, from the file's bytes (for tests).
Result read(const QByteArray& data, const QString& name, qint64 remainingPixels);

} // namespace PsdImport

} // namespace pe
