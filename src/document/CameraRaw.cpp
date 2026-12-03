#include "document/CameraRaw.h"
#include "document/Selection.h"

#include "pixels/AdjustPixels.h"

#include <QFile>
#include <QObject>
#include <QPainter>
#include <QTransform>
#include <QtEndian>
#include <algorithm>
#include <cmath>
#include <memory>
#include <mutex>

namespace pe {

namespace {

double clampTo(double value, double low, double high, double fallback) {
    return std::isfinite(value) ? std::clamp(value, low, high) : fallback;
}

// Camera Raw's process versions turn the calibration sliders by these strengths (the original's summaries).
constexpr double lensStrength = 0.35; // Lens Correction's scale (Filters.swift lensStrength).

} // namespace

QString cameraRawWhiteBalanceName(CameraRawWhiteBalance value) {
    return value == CameraRawWhiteBalance::Auto ? QObject::tr("Auto") : QObject::tr("Custom");
}

QString cameraRawGlowStyleName(CameraRawGlowStyle value) {
    switch (value) {
    case CameraRawGlowStyle::Diffusion: return QObject::tr("Diffusion");
    case CameraRawGlowStyle::Bloom: return QObject::tr("Bloom");
    case CameraRawGlowStyle::Halation: return QObject::tr("Halation");
    }
    return {};
}

QString cameraRawVignetteStyleName(CameraRawVignetteStyle value) {
    switch (value) {
    case CameraRawVignetteStyle::HighlightPriority: return QObject::tr("Highlight Priority");
    case CameraRawVignetteStyle::ColorPriority: return QObject::tr("Color Priority");
    case CameraRawVignetteStyle::PaintOverlay: return QObject::tr("Paint Overlay");
    }
    return {};
}

QString cameraRawProcessName(int version) { return QObject::tr("Version %1").arg(version); }

QString cameraRawProcessSummary(int version) {
    switch (version) {
    case 1: return QObject::tr("Earliest response. Hue, saturation, and shadow tint move about half as far as Version 6.");
    case 2: return QObject::tr("A little stronger than Version 1. The sliders below still fall well short of the current look.");
    case 3: return QObject::tr("Firmer color than Version 2. Primary shifts stay gentler than the current process.");
    case 4: return QObject::tr("The 2012 response. Calibration reaches most of the strength used by Version 6.");
    case 5: return QObject::tr("Close to the current process, with slightly softer primary and shadow shifts.");
    default: return QObject::tr("Current default. The calibration sliders below apply at full strength.");
    }
}

QString cameraRawGroupName(CameraRawGroup group) {
    switch (group) {
    case CameraRawGroup::Light: return QObject::tr("Light");
    case CameraRawGroup::Color: return QObject::tr("Color");
    case CameraRawGroup::Effects: return QObject::tr("Effects");
    case CameraRawGroup::Curve: return QObject::tr("Curve");
    case CameraRawGroup::Mixer: return QObject::tr("Color Mixer");
    case CameraRawGroup::Grading: return QObject::tr("Color Grading");
    case CameraRawGroup::Detail: return QObject::tr("Detail");
    case CameraRawGroup::Optics: return QObject::tr("Optics");
    case CameraRawGroup::Geometry: return QObject::tr("Geometry");
    case CameraRawGroup::Calibration: return QObject::tr("Calibration");
    }
    return {};
}

// MARK: Curve

bool CameraRawCurveSettings::isLinear(const std::vector<QPointF>& p) {
    return p.size() == 2 && p[0] == QPointF(0, 0) && p[1] == QPointF(1, 1);
}

bool CameraRawCurveSettings::adjusts() const {
    return shadows != 0 || darks != 0 || lights != 0 || highlights != 0 || refineSaturation != 0 || !isLinear(rgb) || !isLinear(red)
        || !isLinear(green) || !isLinear(blue);
}

// Image › Curves' smooth curve (a monotone cubic through the points), on 0–1.
double CameraRawCurveSettings::evaluate(const std::vector<QPointF>& p, double x) {
    const int n = int(p.size());
    if (n < 2) return x;
    int last = -1;
    for (int j = 0; j < n; ++j)
        if (p[size_t(j)].x() <= x) last = j;
    const int i = std::min(n - 2, std::max(0, last));
    std::vector<double> d(size_t(n - 1));
    for (int j = 0; j + 1 < n; ++j) {
        const double run = p[size_t(j + 1)].x() - p[size_t(j)].x();
        d[size_t(j)] = run > 0 ? (p[size_t(j + 1)].y() - p[size_t(j)].y()) / run : 0;
    }
    const auto slope = [&](int j) {
        if (j == 0) return d[0];
        if (j == n - 1) return d.back();
        if (d[size_t(j - 1)] * d[size_t(j)] <= 0) return 0.0;
        return 2 / (1 / d[size_t(j - 1)] + 1 / d[size_t(j)]);
    };
    const QPointF a = p[size_t(i)], b = p[size_t(i + 1)];
    const double h = b.x() - a.x();
    if (h <= 0) return std::clamp(a.y(), 0.0, 1.0);
    const double t = std::clamp((x - a.x()) / h, 0.0, 1.0);
    const double y = (2 * t * t * t - 3 * t * t + 1) * a.y() + (t * t * t - 2 * t * t + t) * h * slope(i) + (-2 * t * t * t + 3 * t * t) * b.y()
        + (t * t * t - t * t) * h * slope(i + 1);
    return std::clamp(y, 0.0, 1.0);
}

namespace {

// Bends the tones below `lower` by `low` and above `upper` by `high` (−100–100), black, white and the dividers kept.
// Fitted to Photoshop: Darks −51 dips the curve about 0.1 a quarter of the way up.
double bend(double tone, double lower, double low, double upper, double high) {
    constexpr double strength = 1.66;
    if (tone < lower && lower > 0) return lower * std::pow(tone / lower, std::pow(2, -low / 100 * strength));
    if (tone > upper && upper < 1) {
        const double rest = 1 - upper;
        return 1 - rest * std::pow((1 - tone) / rest, std::pow(2, high / 100 * strength));
    }
    return tone;
}

} // namespace

double CameraRawCurveSettings::parametric(double tone) const {
    if (shadows == 0 && darks == 0 && lights == 0 && highlights == 0) return tone;
    std::vector<QPointF> anchors;
    anchors.reserve(33);
    for (int index = 0; index <= 32; ++index) {
        const double x = index / 32.0;
        anchors.emplace_back(x, bend(bend(x, shadowSplit / 100, shadows, lightSplit / 100, highlights), darkSplit / 100, darks, darkSplit / 100, lights));
    }
    return evaluate(anchors, tone);
}

std::vector<float> CameraRawCurveSettings::toneTable() const {
    std::vector<float> table(256);
    const bool measured = hasMeasuredDividers();
    // The parametric curve is a fixed shape for these sliders: worked out once at its anchors, then looked up.
    std::vector<QPointF> anchors;
    if (!measured && (shadows != 0 || darks != 0 || lights != 0 || highlights != 0)) {
        for (int index = 0; index <= 32; ++index) {
            const double x = index / 32.0;
            anchors.emplace_back(x, bend(bend(x, shadowSplit / 100, shadows, lightSplit / 100, highlights), darkSplit / 100, darks, darkSplit / 100, lights));
        }
    }
    for (int i = 0; i < 256; ++i) {
        const double x = i / 255.0;
        table[size_t(i)] = float(evaluate(rgb, anchors.empty() ? x : evaluate(anchors, x)));
    }
    return table;
}

std::vector<float> CameraRawCurveSettings::channelTable(const std::vector<QPointF>& p) const {
    std::vector<float> table(256);
    for (int i = 0; i < 256; ++i) table[size_t(i)] = float(evaluate(p, i / 255.0));
    return table;
}

std::vector<QPointF>& CameraRawCurveSettings::points(CameraRawPointChannel channel) {
    switch (channel) {
    case CameraRawPointChannel::Red: return red;
    case CameraRawPointChannel::Green: return green;
    case CameraRawPointChannel::Blue: return blue;
    default: return rgb;
    }
}

const std::vector<QPointF>& CameraRawCurveSettings::points(CameraRawPointChannel channel) const {
    return const_cast<CameraRawCurveSettings*>(this)->points(channel);
}

CameraRawCurveSettings CameraRawCurveSettings::nudged(CameraRawPointChannel channel, double tone, double delta) const {
    CameraRawCurveSettings result = *this;
    std::vector<QPointF>& p = result.points(channel);
    if (p.empty()) return result;
    const auto nearest = std::min_element(p.begin(), p.end(), [tone](const QPointF& a, const QPointF& b) {
        return std::abs(a.x() - tone) < std::abs(b.x() - tone);
    });
    nearest->setY(std::clamp(nearest->y() + delta, 0.0, 1.0));
    return result;
}

int CameraRawCurveSettings::region(double tone) const {
    if (tone < shadowSplit / 100) return 0;
    if (tone < darkSplit / 100) return 1;
    if (tone < lightSplit / 100) return 2;
    return 3;
}

double& CameraRawCurveSettings::regionValue(int index) {
    switch (index) {
    case 0: return shadows;
    case 1: return darks;
    case 2: return lights;
    default: return highlights;
    }
}

namespace {

std::vector<QPointF> repaired(const std::vector<QPointF>& points) {
    std::vector<QPointF> sorted;
    for (const QPointF& p : points)
        if (std::isfinite(p.x()) && std::isfinite(p.y())) sorted.push_back(p);
    std::stable_sort(sorted.begin(), sorted.end(), [](const QPointF& a, const QPointF& b) { return a.x() < b.x(); });
    if (sorted.size() < 2) return CameraRawCurveSettings::linear();
    std::vector<QPointF> kept{QPointF(0, std::clamp(sorted.front().y(), 0.0, 1.0))};
    for (size_t i = 1; i + 1 < sorted.size(); ++i) {
        const double x = std::clamp(sorted[i].x(), 0.01, 0.99);
        if (!(x > kept.back().x() + 0.01)) continue;
        kept.emplace_back(x, std::clamp(sorted[i].y(), 0.0, 1.0));
    }
    kept.emplace_back(1, std::clamp(sorted.back().y(), 0.0, 1.0));
    return kept;
}

} // namespace

CameraRawCurveSettings CameraRawCurveSettings::normalized() const {
    CameraRawCurveSettings r = *this;
    r.shadows = clampTo(shadows, -100, 100, 0);
    r.darks = clampTo(darks, -100, 100, 0);
    r.lights = clampTo(lights, -100, 100, 0);
    r.highlights = clampTo(highlights, -100, 100, 0);
    r.refineSaturation = clampTo(refineSaturation, -100, 100, 0);
    r.shadowSplit = clampTo(shadowSplit, 5, 90, 25);
    r.darkSplit = clampTo(darkSplit, r.shadowSplit + 2, 95, 50);
    r.lightSplit = clampTo(lightSplit, r.darkSplit + 2, 98, 75);
    r.rgb = repaired(rgb);
    r.red = repaired(red);
    r.green = repaired(green);
    r.blue = repaired(blue);
    return r;
}

// MARK: Mixer and grading

const std::array<const char*, 8> CameraRawMixerSettings::names{"Reds", "Oranges", "Yellows", "Greens", "Aquas", "Blues", "Purples", "Magentas"};
const std::array<double, 8> CameraRawMixerSettings::centers{0, 30, 60, 120, 180, 240, 270, 300};

bool CameraRawMixerSettings::adjusts() const {
    const auto any = [](const std::array<double, 8>& values) { return std::any_of(values.begin(), values.end(), [](double v) { return v != 0; }); };
    return any(hue) || any(saturation) || any(luminance)
        || std::any_of(points.begin(), points.end(), [](const CameraRawPointColor& p) {
               return p.hueShift != 0 || p.saturationShift != 0 || p.luminanceShift != 0;
           });
}

std::array<double, 8> CameraRawMixerSettings::weights(double degrees) {
    std::array<double, 8> result{};
    for (size_t i = 0; i < 8; ++i) {
        double distance = std::abs(degrees - centers[i]);
        if (distance > 180) distance = 360 - distance;
        result[i] = std::max(0.0, 1 - distance / 40);
    }
    return result;
}

std::vector<float> CameraRawMixerSettings::pointFloats() const {
    std::vector<float> result;
    for (const CameraRawPointColor& p : points)
        for (double v : {p.hue / 360, p.saturation, p.luminance, p.hueShift / 100, p.saturationShift / 100, p.luminanceShift / 100, p.hueRange / 360,
                         p.saturationRange, p.luminanceRange})
            result.push_back(float(v));
    return result;
}

CameraRawPointColor CameraRawPointColor::normalized() const {
    CameraRawPointColor r = *this;
    r.hue = clampTo(hue, 0, 360, 0);
    r.saturation = clampTo(saturation, 0, 1, 0);
    r.luminance = clampTo(luminance, 0, 1, 0);
    r.hueShift = clampTo(hueShift, -100, 100, 0);
    r.saturationShift = clampTo(saturationShift, -100, 100, 0);
    r.luminanceShift = clampTo(luminanceShift, -100, 100, 0);
    r.hueRange = clampTo(hueRange, 5, 180, 30);
    r.saturationRange = clampTo(saturationRange, 0.05, 1, 0.4);
    r.luminanceRange = clampTo(luminanceRange, 0.05, 1, 0.4);
    return r;
}

CameraRawMixerSettings CameraRawMixerSettings::normalized() const {
    CameraRawMixerSettings r = *this;
    for (size_t i = 0; i < 8; ++i) {
        r.hue[i] = clampTo(hue[i], -100, 100, 0);
        r.saturation[i] = clampTo(saturation[i], -100, 100, 0);
        r.luminance[i] = clampTo(luminance[i], -100, 100, 0);
    }
    if (r.points.size() > size_t(maximumPoints)) r.points.resize(size_t(maximumPoints));
    for (CameraRawPointColor& p : r.points) p = p.normalized();
    return r;
}

CameraRawGradeWheel CameraRawGradeWheel::normalized() const {
    return {clampTo(hue, 0, 360, 0), clampTo(saturation, 0, 100, 0), clampTo(luminance, -100, 100, 0)};
}

bool CameraRawGradingSettings::adjusts() const {
    for (int i = 0; i < 4; ++i)
        if (wheel(i).saturation != 0 || wheel(i).luminance != 0) return true;
    return false;
}

CameraRawGradeWheel& CameraRawGradingSettings::wheel(int index) {
    switch (index) {
    case 0: return shadows;
    case 1: return midtones;
    case 2: return highlights;
    default: return global;
    }
}

const CameraRawGradeWheel& CameraRawGradingSettings::wheel(int index) const { return const_cast<CameraRawGradingSettings*>(this)->wheel(index); }

CameraRawGradingSettings CameraRawGradingSettings::normalized() const {
    CameraRawGradingSettings r = *this;
    for (int i = 0; i < 4; ++i) r.wheel(i) = wheel(i).normalized();
    r.blending = clampTo(blending, 0, 100, 50);
    r.balance = clampTo(balance, -100, 100, 0);
    return r;
}

// MARK: Detail, optics, geometry, calibration

CameraRawDetailSettings CameraRawDetailSettings::normalized() const {
    CameraRawDetailSettings r = *this;
    r.sharpenAmount = clampTo(sharpenAmount, 0, 150, 0);
    r.sharpenRadius = clampTo(sharpenRadius, 0, 100, 10);
    r.sharpenDetail = clampTo(sharpenDetail, 0, 100, 25);
    r.sharpenMasking = clampTo(sharpenMasking, 0, 100, 0);
    r.noiseLuminance = clampTo(noiseLuminance, 0, 100, 0);
    r.noiseLuminanceDetail = clampTo(noiseLuminanceDetail, 0, 100, 50);
    r.noiseLuminanceContrast = clampTo(noiseLuminanceContrast, 0, 100, 0);
    r.noiseColor = clampTo(noiseColor, 0, 100, 0);
    r.noiseColorDetail = clampTo(noiseColorDetail, 0, 100, 50);
    r.noiseColorSmoothness = clampTo(noiseColorSmoothness, 0, 100, 50);
    return r;
}

bool CameraRawOpticsSettings::adjusts() const {
    return removeChromaticAberration || enableLensProfile || distortion != 0 || purpleAmount != 0 || greenAmount != 0 || vignetteAmount != 0;
}

double CameraRawOpticsSettings::distortionK(double profileStrength) const {
    return distortion / 100 * profileStrength + (enableLensProfile ? profileDistortion / 100 * profileStrength : 0);
}

CameraRawOpticsSettings CameraRawOpticsSettings::normalized() const {
    CameraRawOpticsSettings r = *this;
    r.profileDistortion = clampTo(profileDistortion, 0, 100, 100);
    r.profileVignetting = clampTo(profileVignetting, 0, 100, 100);
    r.distortion = clampTo(distortion, -100, 100, 0);
    r.purpleAmount = clampTo(purpleAmount, 0, 100, 0);
    r.greenAmount = clampTo(greenAmount, 0, 100, 0);
    r.vignetteAmount = clampTo(vignetteAmount, -100, 100, 0);
    r.vignetteMidpoint = clampTo(vignetteMidpoint, 0, 100, 50);
    r.purpleHueLow = clampTo(purpleHueLow, 0, 360, 270);
    r.purpleHueHigh = clampTo(purpleHueHigh, 0, 360, 310);
    r.greenHueLow = clampTo(greenHueLow, 0, 360, 60);
    r.greenHueHigh = clampTo(greenHueHigh, 0, 360, 120);
    if (r.purpleHueLow > r.purpleHueHigh) std::swap(r.purpleHueLow, r.purpleHueHigh);
    if (r.greenHueLow > r.greenHueHigh) std::swap(r.greenHueLow, r.greenHueHigh);
    return r;
}

namespace {

bool longEnough(const CameraRawGeometryGuide& g) { return std::hypot(g.endX - g.startX, g.endY - g.startY) > 0.01; }

} // namespace

bool CameraRawGeometrySettings::adjusts() const {
    const bool usesGuides = upright == CameraRawUpright::Guided && std::any_of(guides.begin(), guides.end(), longEnough);
    return usesGuides || vertical != 0 || horizontal != 0 || rotate != 0 || aspect != 0 || scale != 0 || offsetX != 0 || offsetY != 0;
}

CameraRawGeometrySettings CameraRawGeometrySettings::normalized() const {
    CameraRawGeometrySettings r = *this;
    r.vertical = clampTo(vertical, -100, 100, 0);
    r.horizontal = clampTo(horizontal, -100, 100, 0);
    r.rotate = clampTo(rotate, -45, 45, 0);
    r.aspect = clampTo(aspect, -100, 100, 0);
    r.scale = clampTo(scale, -100, 100, 0);
    r.offsetX = clampTo(offsetX, -100, 100, 0);
    r.offsetY = clampTo(offsetY, -100, 100, 0);
    r.guides.clear();
    for (const CameraRawGeometryGuide& g : guides)
        if (longEnough(g)) r.guides.push_back(g);
    return r;
}

QImage CameraRawGeometrySettings::apply(const QImage& image) const {
    const CameraRawGeometrySettings s = normalized();
    if (!s.adjusts() || image.isNull()) return image;
    const double w = image.width(), h = image.height();
    // Guided adds what its first line (and a second, when there is one) asks for.
    double v = s.vertical, hz = s.horizontal, turn = s.rotate;
    if (s.upright == CameraRawUpright::Guided && !s.guides.empty()) {
        const CameraRawGeometryGuide& first = s.guides.front();
        const double angle = std::atan2(first.endY - first.startY, first.endX - first.startX) * 180 / M_PI;
        double rotate = -angle;
        if (rotate > 45) rotate -= 90;
        else if (rotate < -45) rotate += 90;
        turn += rotate;
        if (s.guides.size() > 1) {
            const CameraRawGeometryGuide& second = s.guides[1];
            const double a2 = std::atan2(second.endY - second.startY, second.endX - second.startX) * 180 / M_PI;
            if (std::abs(a2) > 45) v += a2 > 0 ? 25 : -25;
            else hz += a2 > 0 ? 25 : -25;
        }
    }
    // The corners where the picture's own land, y measured upward from the bottom as the original's Core Image has it.
    const double strength = s.projection == CameraRawProjection::Perspective ? 1.0 : 0.55;
    const double dv = v / 100 * w * 0.18 * strength, dh = hz / 100 * h * 0.18 * strength;
    const double aspectScale = 1 + s.aspect / 200, zoom = 1 + s.scale / 100;
    const double shiftX = s.offsetX / 100 * w * 0.15, shiftY = s.offsetY / 100 * h * 0.15;
    QPointF corners[4] = {{-dv + shiftX, h + shiftY}, {w + dv + shiftX, h + shiftY}, {w + dh + shiftX, -shiftY}, {-dh + shiftX, -shiftY}};
    const QPointF center(w / 2 + shiftX, h / 2 + shiftY);
    const double radians = turn * M_PI / 180, c = std::cos(radians), sn = std::sin(radians);
    for (QPointF& p : corners) {
        QPointF d = p - center;
        d = QPointF(d.x() * c - d.y() * sn, d.x() * sn + d.y() * c);
        d = QPointF(d.x() * aspectScale, d.y() / aspectScale) * zoom;
        p = center + d;
        p.setY(h - p.y()); // Into the image's own y-down pixels.
    }
    QPolygonF from, to;
    from << QPointF(0, 0) << QPointF(w, 0) << QPointF(w, h) << QPointF(0, h);
    to << corners[0] << corners[1] << corners[2] << corners[3];
    QTransform warp;
    if (!QTransform::quadToQuad(from, to, warp)) return image;
    QImage result(image.size(), QImage::Format_RGBA8888_Premultiplied);
    result.fill(Qt::transparent);
    {
        QPainter painter(&result);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setTransform(warp);
        painter.drawImage(QPointF(0, 0), image.convertToFormat(QImage::Format_RGBA8888_Premultiplied));
    }
    if (!s.constrainCrop) return result.convertToFormat(image.format());
    // Constrain Crop: the empty edges trimmed and what's left fitted back to the frame.
    const QRect crop = opaqueBounds(result);
    if (crop.isEmpty() || crop.size() == result.size()) return result.convertToFormat(image.format());
    QImage fitted(image.size(), QImage::Format_RGBA8888_Premultiplied);
    fitted.fill(Qt::transparent);
    const double factor = std::min(w / crop.width(), h / crop.height());
    const QSizeF drawn(crop.width() * factor, crop.height() * factor);
    {
        QPainter painter(&fitted);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawImage(QRectF(QPointF((w - drawn.width()) / 2, (h - drawn.height()) / 2), drawn), result, crop);
    }
    return fitted.convertToFormat(image.format());
}

bool CameraRawCalibrationSettings::adjusts() const {
    return shadowTint != 0 || redHue != 0 || redSaturation != 0 || greenHue != 0 || greenSaturation != 0 || blueHue != 0 || blueSaturation != 0;
}

CameraRawCalibrationSettings CameraRawCalibrationSettings::normalized() const {
    CameraRawCalibrationSettings r = *this;
    r.process = std::clamp(process, 1, 6);
    r.shadowTint = clampTo(shadowTint, -100, 100, 0);
    r.redHue = clampTo(redHue, -100, 100, 0);
    r.redSaturation = clampTo(redSaturation, -100, 100, 0);
    r.greenHue = clampTo(greenHue, -100, 100, 0);
    r.greenSaturation = clampTo(greenSaturation, -100, 100, 0);
    r.blueHue = clampTo(blueHue, -100, 100, 0);
    r.blueSaturation = clampTo(blueSaturation, -100, 100, 0);
    return r;
}

// MARK: Settings

bool CameraRawSettings::adjusts(CameraRawGroup group) const {
    switch (group) {
    case CameraRawGroup::Light: return adjustsLight();
    case CameraRawGroup::Color: return adjustsColor();
    case CameraRawGroup::Effects: return adjustsEffects();
    case CameraRawGroup::Curve: return curve.adjusts();
    case CameraRawGroup::Mixer: return mixer.adjusts();
    case CameraRawGroup::Grading: return grading.adjusts();
    case CameraRawGroup::Detail: return detail.adjusts();
    case CameraRawGroup::Optics: return optics.adjusts();
    case CameraRawGroup::Geometry: return geometry.adjusts();
    case CameraRawGroup::Calibration: return calibration.adjusts();
    }
    return false;
}

bool CameraRawSettings::isIdentity() const {
    for (int i = 0; i < cameraRawGroupCount; ++i)
        if (adjusts(CameraRawGroup(i))) return false;
    return true;
}

CameraRawSettings CameraRawSettings::normalized() const {
    CameraRawSettings r = *this;
    r.exposure = clampTo(exposure, exposureMin, exposureMax, 0);
    for (double* v : {&r.contrast, &r.highlights, &r.shadows, &r.whites, &r.blacks, &r.temperature, &r.tint, &r.vibrance, &r.saturation, &r.texture,
                      &r.clarity, &r.dehaze, &r.glowRange, &r.glowSpread, &r.glowWarmth, &r.vignetteAmount, &r.vignetteRoundness})
        *v = clampTo(*v, -100, 100, 0);
    r.glow = clampTo(glow, 0, 100, 0);
    r.vignetteMidpoint = clampTo(vignetteMidpoint, 0, 100, 50);
    r.vignetteFeather = clampTo(vignetteFeather, 0, 100, 50);
    r.vignetteHighlights = clampTo(vignetteHighlights, 0, 100, 0);
    r.grainAmount = clampTo(grainAmount, 0, 100, 0);
    r.grainSize = clampTo(grainSize, 0, 100, 25);
    r.grainRoughness = clampTo(grainRoughness, 0, 100, 50);
    r.curve = curve.normalized();
    r.mixer = mixer.normalized();
    r.grading = grading.normalized();
    r.detail = detail.normalized();
    r.optics = optics.normalized();
    r.geometry = geometry.normalized();
    r.calibration = calibration.normalized();
    return r;
}

namespace {

void copyGroup(CameraRawGroup group, const CameraRawSettings& from, CameraRawSettings& to) {
    switch (group) {
    case CameraRawGroup::Light:
        to.exposure = from.exposure, to.contrast = from.contrast, to.highlights = from.highlights;
        to.shadows = from.shadows, to.whites = from.whites, to.blacks = from.blacks;
        break;
    case CameraRawGroup::Color:
        to.whiteBalance = from.whiteBalance, to.temperature = from.temperature, to.tint = from.tint;
        to.vibrance = from.vibrance, to.saturation = from.saturation;
        break;
    case CameraRawGroup::Effects:
        to.texture = from.texture, to.clarity = from.clarity, to.dehaze = from.dehaze;
        to.glow = from.glow, to.glowStyle = from.glowStyle, to.glowRange = from.glowRange, to.glowSpread = from.glowSpread;
        to.glowWarmth = from.glowWarmth;
        to.vignetteAmount = from.vignetteAmount, to.vignetteStyle = from.vignetteStyle, to.vignetteMidpoint = from.vignetteMidpoint;
        to.vignetteRoundness = from.vignetteRoundness, to.vignetteFeather = from.vignetteFeather;
        to.vignetteHighlights = from.vignetteHighlights;
        to.grainAmount = from.grainAmount, to.grainSize = from.grainSize, to.grainRoughness = from.grainRoughness;
        break;
    case CameraRawGroup::Curve: to.curve = from.curve; break;
    case CameraRawGroup::Mixer: to.mixer = from.mixer; break;
    case CameraRawGroup::Grading: to.grading = from.grading; break;
    case CameraRawGroup::Detail: to.detail = from.detail; break;
    case CameraRawGroup::Optics: to.optics = from.optics; break;
    case CameraRawGroup::Geometry: to.geometry = from.geometry; break;
    case CameraRawGroup::Calibration: to.calibration = from.calibration; break;
    }
}

} // namespace

CameraRawSettings CameraRawSettings::resetting(CameraRawGroup group) const {
    CameraRawSettings result = *this;
    copyGroup(group, CameraRawSettings(), result);
    return result;
}

CameraRawSettings CameraRawSettings::showing(const std::array<bool, cameraRawGroupCount>& shown) const {
    CameraRawSettings r = *this;
    if (!shown[size_t(CameraRawGroup::Light)]) r.exposure = r.contrast = r.highlights = r.shadows = r.whites = r.blacks = 0;
    if (!shown[size_t(CameraRawGroup::Color)]) r.temperature = r.tint = r.vibrance = r.saturation = 0;
    if (!shown[size_t(CameraRawGroup::Effects)]) r.texture = r.clarity = r.dehaze = r.glow = r.vignetteAmount = r.grainAmount = 0;
    if (!shown[size_t(CameraRawGroup::Curve)]) r.curve = {};
    if (!shown[size_t(CameraRawGroup::Mixer)]) r.mixer = {};
    if (!shown[size_t(CameraRawGroup::Grading)]) r.grading = {};
    if (!shown[size_t(CameraRawGroup::Detail)]) r.detail = {};
    if (!shown[size_t(CameraRawGroup::Optics)]) r.optics = {};
    if (!shown[size_t(CameraRawGroup::Geometry)]) r.geometry = {};
    if (!shown[size_t(CameraRawGroup::Calibration)]) r.calibration = {};
    return r;
}

// MARK: Tables (CameraRawTables.swift)

namespace {

constexpr int tableSize = 17;
constexpr int composeGrid = 33;
constexpr size_t entries = size_t(tableSize) * tableSize * tableSize * 3;
// White balance: a 9 × 9 grid, Temperature by rows and Tint across, each −100–100 by 25. Then Exposure −5–5 by 0.5;
// Whites, Blacks, Saturation and Vibrance, each −100–100 by 25; Contrast and Highlights (and Shadows', no longer
// read), each at seven brightnesses by seven values; the Color Mixer, Calibration and the parametric curve, −100–100
// by 50; then Color Grading's wheels and luminance sliders.
constexpr int exposureStart = 81, whitesStart = 102, blacksStart = 111, saturationStart = 120, vibranceStart = 129;
constexpr int contrastStart = 138, highlightsStart = 187;
constexpr int mixerStart = 285, calibrationStart = 405, parametricStart = 435;
constexpr int gradingStart = 455, gradingLuminanceStart = 743, tableCount = 763;
const std::vector<double> brightnesses{53, 80, 104, 130, 160, 190, 224};
const std::vector<double> adaptiveValues{-100, -50, -25, 0, 25, 50, 100};

// The file is "CRTZ", the table size, count and step (16-bit little-endian), then qCompress'd planes: for each table
// and channel, each entry's change from no change in steps of `step` levels, as a running difference (the original's
// LZMA file, repacked so Qt can read it).
const uint8_t* loadTables() {
    static std::unique_ptr<uint8_t[]> tables;
    static std::once_flag once;
    std::call_once(once, [] {
        QFile file(QStringLiteral(":/cameraraw/CameraRawTables.bin"));
        if (!file.open(QIODevice::ReadOnly)) return;
        const QByteArray data = file.readAll();
        if (data.size() <= 10 || !data.startsWith("CRTZ")) return;
        const auto field = [&](int at) { return int(uchar(data[at])) | int(uchar(data[at + 1])) << 8; };
        const int step = field(8);
        if (field(4) != tableSize || field(6) != tableCount || step <= 0) return;
        const QByteArray planes = qUncompress(data.mid(10));
        if (size_t(planes.size()) != size_t(tableCount) * entries) return;
        auto made = std::make_unique<uint8_t[]>(size_t(tableCount) * entries);
        const int cells = tableSize * tableSize * tableSize;
        int level[tableSize];
        for (int i = 0; i < tableSize; ++i) level[i] = int(std::lround(i * 255.0 / (tableSize - 1)));
        const auto* bytes = reinterpret_cast<const uint8_t*>(planes.constData());
        for (int table = 0; table < tableCount; ++table) {
            for (int channel = 0; channel < 3; ++channel) {
                const size_t base = size_t(table * 3 + channel) * size_t(cells);
                uint8_t running = 0;
                for (int cell = 0; cell < cells; ++cell) {
                    running = uint8_t(running + bytes[base + size_t(cell)]);
                    const int axis = channel == 0 ? cell / (tableSize * tableSize) : channel == 1 ? (cell / tableSize) % tableSize : cell % tableSize;
                    const int value = level[axis] + int(int8_t(running)) * step;
                    made[size_t(table) * entries + size_t(cell) * 3 + size_t(channel)] = uint8_t(std::clamp(value, 0, 255));
                }
            }
        }
        tables = std::move(made);
    });
    return tables.get();
}

const uint8_t* table(int index) {
    const uint8_t* all = loadTables();
    return all ? all + size_t(index) * entries : nullptr;
}

CameraRawStage blend(const std::vector<std::pair<const uint8_t*, double>>& parts) {
    CameraRawStage stage{};
    for (size_t i = 0; i < parts.size() && i < 8; ++i) {
        stage.table[i] = parts[i].first;
        stage.weight[i] = float(parts[i].second);
    }
    return stage;
}

// The two entries of `points` (rising) either side of `value`, and how far it is between them.
std::pair<int, double> between(double value, const std::vector<double>& points) {
    value = std::clamp(value, points.front(), points.back());
    int index = 0;
    while (index < int(points.size()) - 2 && value > points[size_t(index + 1)]) ++index;
    return {index, (value - points[size_t(index)]) / (points[size_t(index + 1)] - points[size_t(index)])};
}

std::pair<int, double> between(double value, double low, double step, int tables) {
    const double position = std::clamp((value - low) / step, 0.0, double(tables - 1));
    const int index = std::min(tables - 2, int(position));
    return {index, position - index};
}

CameraRawStage stageAt(int start, double value, double low, double step, int tables) {
    const auto [index, fraction] = between(value, low, step, tables);
    return blend({{table(start + index), 1 - fraction}, {table(start + index + 1), fraction}});
}

CameraRawStage fifty(int start, double value) { return stageAt(start, value, -100, 50, 5); }

CameraRawStage adaptive(int start, double value, double brightness) {
    const auto [row, down] = between(brightness, brightnesses);
    const auto [column, across] = between(value, adaptiveValues);
    const int width = int(adaptiveValues.size()), base = start + row * width + column;
    return blend({{table(base), (1 - down) * (1 - across)}, {table(base + 1), (1 - down) * across},
                  {table(base + width), down * (1 - across)}, {table(base + width + 1), down * across}});
}

CameraRawStage whiteBalance(double temperature, double tint) {
    const auto [row, down] = between(temperature, -100, 25, 9);
    const auto [column, across] = between(tint, -100, 25, 9);
    return blend({{table(row * 9 + column), (1 - down) * (1 - across)}, {table(row * 9 + column + 1), (1 - down) * across},
                  {table((row + 1) * 9 + column), down * (1 - across)}, {table((row + 1) * 9 + column + 1), down * across}});
}

std::array<double, 6> calibrationValues(const CameraRawCalibrationSettings& c) {
    return {c.redHue, c.redSaturation, c.greenHue, c.greenSaturation, c.blueHue, c.blueSaturation};
}

// The stages in Camera Raw's order, sliders at zero left out: Calibration, then Light and Color, then the parametric
// curve while its dividers are where Photoshop's were measured. Shadows isn't among them; the ones before it come first.
std::vector<CameraRawStage> stages(const CameraRawSettings& s, const CameraRawBrightness& brightness, int* beforeShadows = nullptr) {
    std::vector<CameraRawStage> result;
    const auto calibration = calibrationValues(s.calibration);
    for (size_t i = 0; i < calibration.size(); ++i)
        if (calibration[i] != 0) result.push_back(fifty(calibrationStart + int(i) * 5, calibration[i]));
    if (s.exposure != 0) result.push_back(stageAt(exposureStart, s.exposure, -5, 0.5, 21));
    if (s.temperature != 0 || s.tint != 0) result.push_back(whiteBalance(s.temperature, s.tint));
    if (s.contrast != 0) result.push_back(adaptive(contrastStart, s.contrast, brightness.brightest));
    if (s.highlights != 0) result.push_back(adaptive(highlightsStart, s.highlights, brightness.logBrightest));
    if (beforeShadows) *beforeShadows = int(result.size());
    if (s.whites != 0) result.push_back(stageAt(whitesStart, s.whites, -100, 25, 9));
    if (s.blacks != 0) result.push_back(stageAt(blacksStart, s.blacks, -100, 25, 9));
    if (s.saturation != 0) result.push_back(stageAt(saturationStart, s.saturation, -100, 25, 9));
    if (s.vibrance != 0) result.push_back(stageAt(vibranceStart, s.vibrance, -100, 25, 9));
    const CameraRawCurveSettings& c = s.curve;
    if (c.hasMeasuredDividers()) {
        const double values[4] = {c.shadows, c.darks, c.lights, c.highlights};
        for (int i = 0; i < 4; ++i)
            if (values[i] != 0) result.push_back(fifty(parametricStart + i * 5, values[i]));
    }
    return result;
}

// Color Grading in the order that composes like Photoshop's: the luminance sliders, the global and midtone wheels, then
// highlights, then shadows. Balance strengthens one of the last two and weakens the other.
std::vector<CameraRawStage> gradingStages(const CameraRawGradingSettings& g) {
    std::vector<CameraRawStage> result;
    for (int i = 0; i < 4; ++i)
        if (g.wheel(i).luminance != 0) result.push_back(fifty(gradingLuminanceStart + i * 5, g.wheel(i).luminance));
    const double balance = g.balance / 100;
    const double highlightShare = std::max(0.0, balance < 0 ? 1 + 1.4 * balance : 1 + 2 * balance);
    const double shadowShare = std::max(0.0, balance < 0 ? 1 - 1.2 * balance : 1 - 1.4 * balance);
    const auto [blendLow, blendUp] = between(g.blending, std::vector<double>{0, 50, 100});
    const auto section = [](int blendIndex, int wheel) {
        switch (blendIndex) {
        case 0: return gradingStart + wheel * 36;
        case 1: return gradingStart + 72 + wheel * 36;
        default: return gradingStart + 216 + wheel * 36;
        }
    };
    struct Wheel {
        int index;
        CameraRawGradeWheel color;
        double share;
        bool blends;
    };
    const Wheel wheels[4] = {{3, g.global, 1, false}, {2, g.midtones, 1, false}, {1, g.highlights, highlightShare, true}, {0, g.shadows, shadowShare, true}};
    for (const Wheel& w : wheels) {
        if (!(w.color.saturation * w.share > 0)) continue;
        const double position = std::fmod(w.color.hue, 360.0) / 30;
        const int first = int(position) % 12, second = (first + 1) % 12;
        const double around = position - int(position);
        const auto [level, up] = between(w.color.saturation * w.share, std::vector<double>{0, 25, 50, 100});
        std::vector<std::pair<const uint8_t*, double>> parts;
        std::vector<std::pair<int, double>> blendings;
        if (w.blends) blendings = {{blendLow, 1 - blendUp}, {blendLow + 1, blendUp}};
        else blendings = {{1, 1}};
        for (const auto& [blendIndex, blendWeight] : blendings) {
            const int base = section(blendIndex, w.index);
            for (const auto& [hue, hueWeight] : {std::pair{first, 1 - around}, std::pair{second, around}})
                for (const auto& [saturation, saturationWeight] : {std::pair{level, 1 - up}, std::pair{level + 1, up}})
                    parts.emplace_back(saturation == 0 ? nullptr : table(base + hue * 3 + saturation - 1), blendWeight * hueWeight * saturationWeight);
        }
        result.push_back(blend(parts));
    }
    return result;
}

// The Color Mixer: luminance, then saturation, then hue.
std::vector<CameraRawStage> mixerStages(const CameraRawMixerSettings& m) {
    std::vector<CameraRawStage> result;
    const std::array<double, 8>* kinds[3] = {&m.luminance, &m.saturation, &m.hue};
    for (int kind = 0; kind < 3; ++kind)
        for (int color = 0; color < 8; ++color)
            if ((*kinds[kind])[size_t(color)] != 0) result.push_back(fifty(mixerStart + (kind * 8 + color) * 5, (*kinds[kind])[size_t(color)]));
    return result;
}

std::vector<float> compose(const std::vector<CameraRawStage>& list) {
    if (list.empty() || !loadTables()) return {};
    std::vector<float> out(size_t(composeGrid) * composeGrid * composeGrid * 3);
    camera_raw_compose(out.data(), composeGrid, list.data(), int(list.size()), tableSize);
    return out;
}

std::vector<float> identityTable() {
    if (!loadTables()) return {};
    std::vector<float> out(size_t(composeGrid) * composeGrid * composeGrid * 3);
    camera_raw_compose(out.data(), composeGrid, nullptr, 0, tableSize);
    return out;
}

// Curve, Color Mixer and Color Grading folded into a composed table, so they cost a pixel nothing more than its lookup.
std::vector<float> foldingColor(const CameraRawSettings& s, std::vector<float> table) {
    if (table.empty()) table = identityTable();
    if (table.empty()) return table;
    const CameraRawCurveSettings curve = s.curve.normalized();
    if (curve.adjusts()) {
        const auto tone = curve.toneTable(), red = curve.channelTable(curve.red), green = curve.channelTable(curve.green);
        const auto blue = curve.channelTable(curve.blue);
        camera_raw_table_curves(table.data(), composeGrid, tone.data(), red.data(), green.data(), blue.data());
    }
    std::vector<CameraRawStage> list = mixerStages(s.mixer.normalized());
    const std::vector<CameraRawStage> grading = gradingStages(s.grading.normalized());
    list.insert(list.end(), grading.begin(), grading.end());
    if (!list.empty()) camera_raw_compose_onto(table.data(), composeGrid, list.data(), int(list.size()), tableSize);
    return table;
}

// MARK: Shadows (CameraRawShadows.swift)

struct ShadowTables {
    double normalFrom = 0;
    std::vector<double> amounts;
    std::vector<std::vector<std::vector<float>>> coefficients; // By set (small, normal), then amount.
    int xCount = 0, kCount = 0;
    float xLow = 0, xStep = 0, kLow = 0, kStep = 0;
};

const ShadowTables* shadowTables() {
    static std::optional<ShadowTables> tables;
    static std::once_flag once;
    std::call_once(once, [] {
        QFile file(QStringLiteral(":/cameraraw/CameraRawShadows.bin"));
        if (!file.open(QIODevice::ReadOnly)) return;
        const QByteArray data = file.readAll();
        if (data.size() <= 34 || !data.startsWith("CRS2")) return;
        const auto* bytes = reinterpret_cast<const uchar*>(data.constData());
        const auto int16 = [&](int at) { return int(qFromLittleEndian<qint16>(bytes + at)); };
        const auto real = [&](int at) { return qFromLittleEndian<float>(bytes + at); };
        const int sets = int16(4), amounts = int16(6), xCount = int16(8), kCount = int16(10), terms = int16(12);
        const int per = xCount * kCount * terms, header = 34;
        if (sets != 2 || amounts <= 0 || terms != 3 || data.size() != header + amounts * 4 + sets * amounts * per * 4) return;
        ShadowTables t;
        for (int a = 0; a < amounts; ++a) t.amounts.push_back(real(header + a * 4));
        const int start = header + amounts * 4;
        t.coefficients.resize(size_t(sets));
        for (int s = 0; s < sets; ++s)
            for (int a = 0; a < amounts; ++a) {
                std::vector<float> values(static_cast<size_t>(per));
                for (int i = 0; i < per; ++i) values[size_t(i)] = real(start + ((s * amounts + a) * per + i) * 4);
                t.coefficients[size_t(s)].push_back(std::move(values));
            }
        t.normalFrom = real(14);
        t.xCount = xCount, t.kCount = kCount;
        t.xLow = real(18), t.xStep = real(22), t.kLow = real(26), t.kStep = real(30);
        tables = std::move(t);
    });
    return tables ? &*tables : nullptr;
}

// The coefficients at `amount` for one set: the fitted amounts either side blended, zero being no change.
std::vector<float> shadowCoefficients(double amount, int set, const ShadowTables& t) {
    std::vector<std::pair<double, const std::vector<float>*>> points;
    for (size_t i = 0; i < t.amounts.size(); ++i) points.emplace_back(t.amounts[i], &t.coefficients[size_t(set)][i]);
    points.emplace_back(0, nullptr);
    std::sort(points.begin(), points.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    const double value = std::clamp(amount, points.front().first, points.back().first);
    size_t index = 0;
    while (index < points.size() - 2 && value > points[index + 1].first) ++index;
    const auto& [low, lower] = points[index];
    const auto& [high, upper] = points[index + 1];
    const float f = float((value - low) / (high - low));
    const size_t count = t.coefficients[size_t(set)][0].size();
    std::vector<float> result(count);
    for (size_t i = 0; i < count; ++i) result[i] = (lower ? (*lower)[i] : 0) * (1 - f) + (upper ? (*upper)[i] : 0) * f;
    return result;
}

void applyShadows(double amount, uint8_t* pixels, int width, int height, size_t stride, double scale) {
    const ShadowTables* t = shadowTables();
    if (amount == 0 || !t) return;
    // Photoshop lifts a picture under about 1020 pixels on its long side much less; which set applies goes by the
    // layer's own size, so a smaller preview matches the result.
    const double longSide = std::max(width, height) / (scale > 0 ? scale : 1);
    const std::vector<float> c = shadowCoefficients(amount, longSide >= t->normalFrom ? 1 : 0, *t);
    adjust_camera_raw_shadows(pixels, size_t(width), size_t(height), stride, c.data(), t->xCount, t->xLow, t->xStep, t->kCount, t->kLow, t->kStep);
}

CameraRawBrightness measure(const uint8_t* pixels, int width, int height, size_t stride) {
    double out[3] = {0, 0, 0};
    camera_raw_statistics(pixels, size_t(width), size_t(height), stride, out);
    return {out[0] * 255, out[1] * 255, out[2] * 255};
}

// Curve, then Color Mixer, then Color Grading as a pass of their own (point colors and Refine Saturation need it).
void applyCurveColor(const CameraRawSettings& s, uint8_t* pixels, int width, int height, size_t stride, int visualize) {
    const CameraRawCurveSettings curve = s.curve.normalized();
    const CameraRawMixerSettings mixer = s.mixer.normalized();
    const CameraRawGradingSettings grading = s.grading.normalized();
    const auto tone = curve.toneTable(), red = curve.channelTable(curve.red), green = curve.channelTable(curve.green);
    const auto blue = curve.channelTable(curve.blue);
    // The eight colors' sliders and the grading come from the measured tables; the formula's are left at zero.
    const std::vector<float> mixerFloats(24, 0.0f), grade(12, 0.0f);
    const std::vector<float> mixerTable = compose(mixerStages(mixer));
    const std::vector<float> gradeTable = compose(gradingStages(grading));
    const std::vector<float> points = mixer.pointFloats();
    adjust_camera_raw_curve_color(pixels, size_t(width), size_t(height), stride, tone.data(), red.data(), green.data(), blue.data(),
                                  curve.refineSaturation / 100, mixerFloats.data(), int(mixer.points.size()), points.empty() ? nullptr : points.data(),
                                  grade.data(), grading.blending / 100, grading.balance / 100, visualize,
                                  mixerTable.empty() ? nullptr : mixerTable.data(), gradeTable.empty() ? nullptr : gradeTable.data(), composeGrid);
}

} // namespace

bool CameraRaw::hasTables() { return loadTables() != nullptr; }

CameraRawBrightness CameraRaw::brightness(const QImage& image) {
    if (image.isNull()) return {};
    const QImage pixels = image.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    return measure(pixels.constBits(), pixels.width(), pixels.height(), size_t(pixels.bytesPerLine()));
}

QImage CameraRaw::apply(const QImage& image, const CameraRawSettings& raw, const CameraRawRun& run) {
    if (image.isNull()) return image;
    const CameraRawSettings s = raw.normalized();
    const bool clipping = run.clipping.has_value();
    if (s.isIdentity() && !clipping && run.visualizePointColor < 0 && !run.sharpenMask) return image;
    const double scale = run.scale > 0 ? run.scale : 1;
    // Curve, Color Mixer and Color Grading go into the one composed table with Light and Color, unless point colors or
    // Refine Saturation (which the curve pass draws) are in play.
    const bool foldsColor = !clipping && !run.sharpenMask && run.visualizePointColor < 0 && s.mixer.points.empty() && s.curve.refineSaturation == 0;
    const bool colorAdjusts = s.curve.adjusts() || s.mixer.adjusts() || s.grading.adjusts();
    const bool paintColor = !foldsColor && !clipping && !run.sharpenMask && (colorAdjusts || run.visualizePointColor >= 0);
    const bool paintEffects = !clipping && !run.sharpenMask && s.adjustsEffects();
    const bool paintDetailOptics = !clipping && (s.detail.adjusts() || s.optics.adjusts() || run.sharpenMask);
    QImage source = image;
    if (!clipping && !run.sharpenMask && run.visualizePointColor < 0 && s.geometry.adjusts()) source = s.geometry.apply(source);
    QImage result = source.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    uint8_t* pixels = result.bits();
    const int width = result.width(), height = result.height();
    const size_t stride = size_t(result.bytesPerLine());
    const bool adaptive = s.contrast != 0 || s.highlights != 0;
    const CameraRawBrightness brightness = adaptive ? run.brightness.value_or(measure(pixels, width, height, stride)) : CameraRawBrightness{};
    if (!clipping && !run.sharpenMask && s.calibration.shadowTint != 0)
        // The primaries' hue and saturation come from the measured tables with Light and Color; this draws Shadows Tint.
        adjust_camera_raw_calibration(pixels, size_t(width), size_t(height), stride, s.calibration.shadowTint, 0, 0, 0, 0, 0, 0, s.calibration.process);
    // Shadows adapts region by region, so it can't join the color table: the stages before it run, then it, then the rest.
    int before = 0;
    const std::vector<CameraRawStage> all = stages(s, brightness, &before);
    const bool shadows = s.shadows != 0 && shadowTables();
    std::vector<CameraRawStage> after = all;
    if (shadows) {
        const std::vector<CameraRawStage> first(all.begin(), all.begin() + before);
        if (const std::vector<float> table = compose(first); !table.empty())
            adjust_camera_raw(pixels, size_t(width), size_t(height), stride, table.data(), composeGrid, 0);
        applyShadows(s.shadows, pixels, width, height, stride, scale);
        after.assign(all.begin() + before, all.end());
    }
    std::vector<float> composed = compose(after);
    if (foldsColor && colorAdjusts) composed = foldingColor(s, std::move(composed));
    if (!composed.empty() || clipping)
        adjust_camera_raw(pixels, size_t(width), size_t(height), stride, composed.empty() ? nullptr : composed.data(), composeGrid,
                          clipping ? int(*run.clipping) : 0);
    if (paintColor) applyCurveColor(s, pixels, width, height, stride, run.visualizePointColor);
    if (paintEffects) {
        if (s.texture != 0 || s.clarity != 0 || s.dehaze != 0 || s.glow != 0 || s.vignetteAmount != 0)
            adjust_camera_raw_effects(pixels, size_t(width), size_t(height), stride, s.texture, s.clarity, s.dehaze, s.glow, int(s.glowStyle),
                                      s.glowRange, s.glowSpread, s.glowWarmth, s.vignetteAmount, s.vignetteMidpoint, s.vignetteRoundness,
                                      s.vignetteFeather, s.vignetteHighlights, int(s.vignetteStyle), scale);
        if (s.grainAmount > 0)
            adjust_grain(pixels, size_t(width), size_t(height), stride, s.grainAmount, s.grainKernelSize(), s.grainRoughness, run.seed, 0, 0, 1 / scale);
    }
    if (paintDetailOptics) {
        const CameraRawDetailSettings& d = s.detail;
        const CameraRawOpticsSettings& o = s.optics;
        if (run.sharpenMask) {
            adjust_camera_raw_sharpen_mask_overlay(pixels, size_t(width), size_t(height), stride, d.sharpenRadius, d.sharpenDetail, d.sharpenMasking,
                                                   scale);
        } else {
            if (o.adjusts())
                adjust_camera_raw_optics(pixels, size_t(width), size_t(height), stride, o.removeChromaticAberration ? 1 : 0, o.enableLensProfile ? 1 : 0,
                                         o.profileDistortion, o.profileVignetting, o.distortionK(lensStrength), o.purpleAmount, o.purpleHueLow,
                                         o.purpleHueHigh, o.greenAmount, o.greenHueLow, o.greenHueHigh, o.vignetteAmount, o.vignetteMidpoint, scale,
                                         table(exposureStart), tableSize);
            if (d.adjusts())
                adjust_camera_raw_detail(pixels, size_t(width), size_t(height), stride, d.sharpenAmount, d.sharpenRadius, d.sharpenDetail,
                                         d.sharpenMasking, d.noiseLuminance, d.noiseLuminanceDetail, d.noiseLuminanceContrast, d.noiseColor,
                                         d.noiseColorDetail, d.noiseColorSmoothness, scale);
        }
    }
    return result.convertToFormat(image.format());
}

QImage CameraRaw::clippingOverlay(const QImage& image, bool shadows, bool highlights) {
    if (!shadows && !highlights) return image;
    QImage result = image.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    result.detach();
    adjust_camera_raw_clip_overlay(result.bits(), size_t(result.width()), size_t(result.height()), size_t(result.bytesPerLine()), shadows ? 1 : 0,
                                   highlights ? 1 : 0);
    return result.convertToFormat(image.format());
}

std::optional<std::pair<double, double>> CameraRaw::neutralize(double red, double green, double blue) {
    if (!loadTables() || std::min({red, green, blue}) <= 1e-4) return std::nullopt;
    const auto cast = [&](double temperature, double tint) {
        CameraRawStage stage = whiteBalance(temperature, tint);
        double color[3] = {red, green, blue};
        camera_raw_stage_color(&stage, tableSize, color);
        return std::max({color[0], color[1], color[2]}) - std::min({color[0], color[1], color[2]});
    };
    double bestTemperature = 0, bestTint = 0, best = cast(0, 0);
    for (const auto& [step, reach] : {std::pair{10.0, 100.0}, std::pair{2.0, 10.0}, std::pair{0.5, 2.0}}) {
        const double centerTemperature = bestTemperature, centerTint = bestTint;
        for (double temperature = centerTemperature - reach; temperature <= centerTemperature + reach + 1e-9; temperature += step)
            for (double tint = centerTint - reach; tint <= centerTint + reach + 1e-9; tint += step) {
                if (std::abs(temperature) > 100 || std::abs(tint) > 100) continue;
                const double found = cast(temperature, tint);
                if (found < best) best = found, bestTemperature = temperature, bestTint = tint;
            }
    }
    return std::pair{bestTemperature, bestTint};
}

namespace {

double decode(double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); }
double encode(double v) { return v <= 0.0031308 ? v * 12.92 : 1.055 * std::pow(v, 1 / 2.4) - 0.055; }

} // namespace

std::optional<std::pair<double, double>> CameraRaw::autoBalance(const QImage& image) {
    if (image.isNull()) return std::nullopt;
    const QImage pixels = image.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    double red = 0, green = 0, blue = 0, count = 0;
    for (int y = 0; y < pixels.height(); ++y) {
        const uchar* row = pixels.constScanLine(y);
        for (int x = 0; x < pixels.width(); ++x) {
            const double alpha = row[x * 4 + 3];
            if (alpha == 0) continue;
            red += decode(std::min(1.0, row[x * 4] / alpha));
            green += decode(std::min(1.0, row[x * 4 + 1] / alpha));
            blue += decode(std::min(1.0, row[x * 4 + 2] / alpha));
            count += 1;
        }
    }
    if (count == 0) return std::nullopt;
    return neutralize(encode(red / count), encode(green / count), encode(blue / count));
}

double CameraRaw::hueDegrees(double red, double green, double blue) {
    const double high = std::max({red, green, blue}), low = std::min({red, green, blue}), chroma = high - low;
    if (chroma <= 1e-6) return 0;
    double hue;
    if (high == red) hue = (green - blue) / chroma;
    else if (high == green) hue = 2 + (blue - red) / chroma;
    else hue = 4 + (red - green) / chroma;
    double degrees = hue * 60;
    if (degrees < 0) degrees += 360;
    return degrees;
}

// MARK: Scope

double CameraRawScope::peak() const {
    // Levels' histogram scale (LevelsHistogramDisplay.scale): the tallest bin, but no more than four times a typical
    // one, so a spike at black or white doesn't flatten the rest.
    const auto scale = [](const std::vector<double>& bins) {
        double peak = 0;
        std::vector<double> interior;
        for (size_t i = 0; i < bins.size(); ++i) {
            if (!std::isfinite(bins[i]) || bins[i] <= 0) continue;
            peak = std::max(peak, bins[i]);
            if (i > 0 && i + 1 < bins.size()) interior.push_back(bins[i]);
        }
        if (peak <= 0) return 0.0;
        if (interior.empty()) return peak;
        std::sort(interior.begin(), interior.end());
        return std::min(peak, interior[size_t(double(interior.size() - 1) * 0.95)] * 4);
    };
    return std::max({scale(red), scale(green), scale(blue)});
}

CameraRawScope CameraRawScope::make(const QImage& image) {
    CameraRawScope scope;
    scope.red.assign(binCount, 0);
    scope.green.assign(binCount, 0);
    scope.blue.assign(binCount, 0);
    scope.vectorscope.assign(size_t(scopeSide) * scopeSide, 0);
    if (image.isNull()) return scope;
    const QImage pixels = image.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    const int step = qint64(pixels.width()) * pixels.height() <= 4'000'000 ? 4 : 8;
    std::vector<double> bins(size_t(binCount) * 3, 0);
    camera_raw_scope(pixels.constBits(), size_t(pixels.width()), size_t(pixels.height()), size_t(pixels.bytesPerLine()), step, bins.data(),
                     scope.vectorscope.data(), scopeSide);
    std::copy(bins.begin(), bins.begin() + binCount, scope.red.begin());
    std::copy(bins.begin() + binCount, bins.begin() + 2 * binCount, scope.green.begin());
    std::copy(bins.begin() + 2 * binCount, bins.end(), scope.blue.begin());
    return scope;
}

} // namespace pe
