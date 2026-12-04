#pragma once

#include <QByteArray>
#include <QColor>
#include <QImage>
#include <QList>
#include <QString>
#include <QStringList>

#include <memory>
#include <optional>

namespace pe {

// A CMYK output profile: how a press or printer turns ink amounts into color, read from an ICC file (CMYK.swift, from
// Compositor, MIT).
struct CmykProfile {
    QString name;
    QByteArray data;
    // The profile in `data`, when it is a CMYK profile.
    static std::optional<CmykProfile> make(const QString& name, const QByteArray& data);
    friend bool operator==(const CmykProfile& a, const CmykProfile& b) { return a.name == b.name && a.data == b.data; }
};

// CMYK for print, from documents that stay RGB: a proof of the chosen profile on the canvas (View › CMYK › Proof Colors)
// and export through it (Export As, JPEG, TIFF or PDF). Ink values are never edited directly; what printing changes is
// mostly how saturated a color can be, which the proof shows on the RGB screen. Color management through Little CMS.
namespace Cmyk {

// Where the system keeps color profiles the app can read, and where profiles loaded with Load Profile go.
QStringList folders();
QString loadedFolder();

// Every CMYK profile there is to choose, by name.
QList<CmykProfile> installed();
// Takes in a profile picked with Load Profile: kept as a copy, and chosen. Empty `error` when it worked.
std::optional<CmykProfile> load(const QString& path, QString* error = nullptr);
// A CMYK profile embedded in a file (a CMYK PSD, JPEG or TIFF), named as it names itself; none when it isn't one.
std::optional<CmykProfile> embedded(const QByteArray& data);
// A file came in as CMYK through `profile`: kept, as Load Profile keeps one, and chosen, so proofing and CMYK export go
// back to the inks it was made for.
CmykProfile adopt(const CmykProfile& profile);
// The profile proofing and CMYK export use: the one last chosen, or a generic one, or the first there is.
std::optional<CmykProfile> chosen();
void setChosen(const std::optional<CmykProfile>& profile);
QString notCmykMessage();

// Ink: four bytes a pixel, C, M, Y, K, 0 for no ink and 255 for full, rows packed.
struct InkImage {
    QSize size;
    QByteArray pixels;
    bool isNull() const { return pixels.isEmpty(); }
};
// `image` in the profile's inks, over `matte` where it's clear (ink has no transparency; paper shows): relative
// colorimetric, as Photoshop converts by default, so colors the press can't reach go to the nearest it can.
InkImage convert(const QImage& image, const CmykProfile& profile, QColor matte);
// Inks back to sRGB through the profile, for the export preview.
QImage toRgb(const InkImage& ink, const CmykProfile& profile);
// CMYK pixels (four bytes each, 0 no ink) to sRGB through `profile`, for files that came in as CMYK.
QImage cmykToRgb(const uchar* cmyk, int width, int height, qsizetype bytesPerLine, const CmykProfile& profile, bool inverted);

// MARK: Proofing

// Points along each side of the proof's color lookups.
constexpr int dimension = 33;
// Color lookups for the canvas, made once a profile, red fastest: `proof` takes each RGB color to the one printing it
// through the profile gives back; `warning` is the same, but marks gray the colors it can't print as they are; `marked`
// leaves colors as they are and marks those gray (the gamut warning without the proof).
struct ProofLookups {
    QByteArray proof, warning, marked; // dimension³ × RGB bytes.
};
std::shared_ptr<const ProofLookups> proofLookups(const CmykProfile& profile);
// `image` on white paper through a lookup: opaque, in the image's own 8-bit format.
QImage applyLookup(const QImage& image, const QByteArray& lookup);

} // namespace Cmyk
} // namespace pe
