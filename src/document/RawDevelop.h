#pragma once

#include <QImage>
#include <QString>

#include <memory>
#include <optional>

// A camera RAW holds more range than a layer can, so what to keep is chosen before it comes in (RawDevelopSheet.swift,
// RawImporter.swift, from Compositor, MIT): exposure, white balance as a color temperature and tint, Boost (the
// camera-like contrast curve), noise reduction and highlight recovery. With LibRaw the file is developed again for
// each choice; through Windows' own codec only the as-shot picture is there, so white balance and exposure change it
// afterwards and the rest isn't offered.
namespace pe::RawDevelop {

struct Settings {
    double exposure = 0;        // Stops, −3–3.
    double temperature = 5500;  // Kelvin, 2000–12000.
    double tint = 0;            // −150 (green) – 150 (magenta).
    double boost = 1;           // 0 flat – 1 the camera-like curve.
    double noiseReduction = 0;  // 0–1.
    bool lensCorrection = false;
    bool highlightRecovery = false;

    // As the camera set it, for Reset.
    double asShotTemperature = 5500, asShotTint = 0;
    bool supportsNoiseReduction = false, supportsLensCorrection = false, supportsHighlightRecovery = false;

    static constexpr double exposureMin = -3, exposureMax = 3, temperatureMin = 2000, temperatureMax = 12000;
    static constexpr double tintMin = -150, tintMax = 150;

    bool isAsShot() const;
    void reset();
    Settings clamped() const;
    friend bool operator==(const Settings&, const Settings&) = default;
};

// The file's as-shot settings, and what this build can change for it; none when it can't be read.
std::optional<Settings> asShot(const QString& path);

// The file developed with `settings`, as 16-bit RGBA (premultiplied, opaque) turned upright; `limit` caps the longer
// side for a quick preview (0 for the full frame). Null when it can't be read.
QImage develop(const QString& path, const Settings& settings, int limit = 0);

// White balance and exposure applied to an as-shot picture (Windows' codec), and Boost: for when the file can't be
// developed again. Exposed for tests.
QImage adjusted(const QImage& asShot, const Settings& settings);

// The white of a color temperature and tint as linear sRGB, green 1 (CIE daylight and Planckian locus).
void whiteOf(double kelvin, double tint, double rgb[3]);
// The temperature and tint whose white is `rgb` (linear sRGB).
void temperatureOf(const double rgb[3], double& kelvin, double& tint);

} // namespace pe::RawDevelop
