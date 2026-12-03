#pragma once

#include <QImage>
#include <QString>
#include <vector>

// Filter › Remove Background (SubjectRemoval.swift and GuidedMatte.swift, from Compositor, MIT): the background hidden
// behind a layer mask, keeping the subject. The original asks Apple's Vision for the subject; here it comes from
// `SubjectFinder` (the subject model, or the layer's own transparency), and everything the panel offers is done to that
// mask afterwards.
namespace pe {

// Basic is the subject mask as it comes, which is quick; Advanced refines it against the layer's own detail.
enum class BackgroundQuality { Basic, Advanced };

struct BackgroundSettings {
    BackgroundQuality quality = BackgroundQuality::Basic;
    // How far the mask is pulled onto the image's own edges (0 off, in layer pixels, 0–40).
    double refine = 12;
    // Pushes the mask's grays toward black and white, 0–100, clearing haze in thin areas.
    double contrast = 25;
    // Contracts (negative) or expands (positive) the mask's edge, in layer pixels, −10–10.
    double shiftEdge = 0;
    BackgroundSettings normalized() const;
    friend bool operator==(const BackgroundSettings&, const BackgroundSettings&) = default;
};

QString backgroundQualityName(BackgroundQuality quality); // "Basic", "Advanced".

// Guided filtering (He, Sun & Tang): a mask pulled onto the edges of the image it came from, which recovers hair and
// fur a segmentation model cuts straight through. Both 0–1 and the same size; `epsilon` decides how much of an edge
// in the guide counts.
namespace GuidedMatte {
std::vector<float> filter(const std::vector<float>& mask, const std::vector<float>& guide, int width, int height, int radius,
                          float epsilon);
// `mask` (Grayscale8) refined against `guide`, at its size: done on a copy at most `limit` on its longer side (the
// radius shrinking with it), then drawn back up.
QImage refine(const QImage& mask, const QImage& guide, double radius, int limit);
} // namespace GuidedMatte

namespace SubjectRemoval {
// The layer mask: white over the subject, black over the background, the size of `image` (the layer's own pixels).
// `subject` is the finder's mask, any size. Refining is done on a copy at most `limit` on its longer side.
QImage mask(const QImage& image, const QImage& subject, const BackgroundSettings& settings, int limit = 1 << 30);
// Both masks hide: what either one hides stays hidden (Grayscale8, the same size).
QImage combined(const QImage& mask, const QImage& existing);
// The preview: `image` with its background made clear by the same mask the commit lays down (its format kept).
QImage cutOut(const QImage& image, const QImage& subject, const BackgroundSettings& settings);
QString noSubjectMessage();
} // namespace SubjectRemoval

} // namespace pe
