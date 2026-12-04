#pragma once

#include <QColor>
#include <QImage>
#include <QPointF>
#include <QString>
#include <functional>
#include <optional>
#include <vector>

// Filter › Rim Light and Filter › Volumetric Light (RimLight.swift, VolumetricLight.swift, MetalRimLight.swift and
// MetalVolumetricLight.swift, from Compositor, MIT): light added to a photo around its subject. The original finds the
// subject with Apple's Vision and the depth with a downloaded model; here they come from `SubjectFinder` (the layer's
// own transparency until a model is installed), and the lighting itself runs on the CPU.
namespace pe {

// One of Rim Light's lights: where it comes from (degrees counterclockwise from the right), its color, how strong it
// is, how far it wraps around the edges and how hard its inner edge is, each 0–100.
struct RimLight {
    double angle = 135;
    QColor color = QColor::fromRgbF(1, 0.86f, 0.7f);
    double strength = 50;
    double width = 30;
    double choke = 0;
    friend bool operator==(const RimLight&, const RimLight&) = default;
};

// Up to `maximumLights` lights behind the subject that catch its edges, and how much of their light glows in the air
// around it, 0–100.
struct RimLightSettings {
    static constexpr int maximumLights = 3;
    std::vector<RimLight> lights{RimLight()};
    double glow = 10;
    // What the next added light starts as: from across the ones there, in a color that sets them off.
    RimLight nextLight() const;
    bool isIdentity() const;
    RimLightSettings normalized() const;
    friend bool operator==(const RimLightSettings&, const RimLightSettings&) = default;
};

// A light placed on the image (`center`, in the document; none puts it on the layer's brightest area), its beams
// through the air and the haze it lights, each 0–100.
struct VolumetricLightSettings {
    std::optional<QPointF> center;
    QColor color = QColor::fromRgbF(1, 0.86f, 0.68f);
    double intensity = 30;
    double length = 0;
    double haze = 60;
    double size = 20;
    double shafts = 0;
    // How far into the scene the haze begins, by the photo's own spread of depths.
    double distance = 30;
    // How far depths bunched together are spread out (needs the depth).
    double depthContrast = 0;
    // The subject stands clear of the haze rather than taking its own depth's share.
    bool keepsSubjectClear = true;
    bool isIdentity() const { return intensity == 0 && haze == 0; }
    VolumetricLightSettings normalized() const;
    friend bool operator==(const VolumetricLightSettings&, const VolumetricLightSettings&) = default;
};

// Where the subject and the depth come from. A finder returns a Grayscale8 image the size of the picture it's given
// (white over the subject, or white near), or a null image when it finds none.
namespace SubjectFinder {
using Finder = std::function<QImage(const QImage& picture)>;
using Ready = std::function<bool()>;
// Installed by the app when it can run a model; `ready` says whether the model is here yet. None, or not ready,
// leaves the layer's own transparency.
void setSubjectFinder(Finder finder, Ready ready = {});
void setDepthFinder(Finder finder, Ready ready = {});
bool hasSubjectModel();
bool hasDepthModel();
// The subject as the picture's own transparency shows it (a cut-out layer), without asking a model.
QImage fromTransparency(const QImage& picture);
// The subject in `picture`: from the model when there is one, otherwise from the picture's own transparency (a
// cut-out layer); null when neither finds one.
QImage subject(const QImage& picture);
// How near each part of `picture` is, white nearest; null without the model.
QImage depth(const QImage& picture);
} // namespace SubjectFinder

namespace LightEffects {
// The rims over `image` (premultiplied, its format kept); `subject` is a Grayscale8 mask of its size.
QImage rimLight(const QImage& image, const QImage& subject, const RimLightSettings& settings);
// The beams and haze over `image`, the light at `light` in its pixels; `subject` and `depth` may be null.
QImage volumetricLight(const QImage& image, const QImage& subject, const QImage& depth, const VolumetricLightSettings& settings,
                       QPointF light);
// Extract Depth: the depth the haze goes by, as Depth Contrast and Keep Subject Clear shape it, opaque gray (white
// near, black far), the size of `depth`.
QImage depthMap(const QImage& depth, const QImage& subject, const VolumetricLightSettings& settings);
// Where a light starts: in the biggest bright area of `image`, at its brightest, in its pixels.
QPointF brightestPoint(const QImage& image);
QString noSubjectMessage();
} // namespace LightEffects

} // namespace pe
