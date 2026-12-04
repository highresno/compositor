#pragma once

#include <memory>

#include "document/Cmyk.h"

#include <QImage>
#include <QList>
#include <QSizeF>
#include <QString>

#include <optional>

namespace pe {

namespace RawDevelop {
struct Settings;
}

// Image files brought in as layers (ImageImporter.swift): what Qt's readers open (JPEG, PNG, TIFF, WebP, BMP, GIF's
// first frame), SVG and PDF drawn into pixels, and HEIC/HEIF and camera RAW through the system's or a library's decoder.
namespace ImageImport {

struct Picture {
    QImage image; // Premultiplied RGBA, 8 or 16 bits a channel.
    QString name; // The layer's name.
    std::shared_ptr<const QByteArray> hdr; // An HDR picture's OpenEXR, which `image` is the copy shown of (Hdr.h).
};

struct Result {
    QList<Picture> pictures;           // Bottom to top as they're to be stacked; a PDF's page 1 last, on top.
    std::optional<double> resolution;  // A new canvas's pixels per inch, when the file says.
    bool isRaw = false;                // A camera RAW, which goes on to its develop step.
    // A CMYK JPEG or TIFF came in through this profile (its own, or a generic one): proofing goes back to it.
    std::optional<CmykProfile> cmykProfile;
    QString error;                     // Empty on success.
};

// Pages make a new canvas at this resolution: sharp enough to print, and a Letter page 2550 × 3300.
constexpr double pdfResolution = 300;

// `fitting` is the canvas an SVG or PDF is drawn to fit; without one, an SVG comes in at the size it declares and a
// PDF's pages at pdfResolution. `remainingPixels` is what's left of the document's budget.
// A camera RAW comes in developed with `raw` (RawDevelop.h), or as shot without.
Result decode(const QString& path, std::optional<QSizeF> fitting, qint64 remainingPixels, const RawDevelop::Settings* raw = nullptr);

bool isRaw(const QString& path);
bool isPdf(const QString& path);
bool isSvg(const QString& path);
bool isHeif(const QString& path);
// Whether this build can read the kind: PDF, HEIF and RAW each need their decoder.
bool canReadPdf();
bool canReadHeif();
bool canReadRaw();
// The patterns an Open or Import dialog offers ("*.png" …).
QStringList filePatterns();

} // namespace ImageImport

} // namespace pe
