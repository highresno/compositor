// Layer effects (LayerEffects.swift, from Compositor, MIT): the model, the manifest's "effects" object and the CPU
// renderer, which follows the original's Core Graphics path step for step.

#include "document/LayerEffects.h"

#include <QCoreApplication>
#include <QJsonValue>
#include <QMutex>
#include <QPainter>
#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace pe {

namespace {

constexpr double pi = 3.14159265358979323846;

bool inRange(double value, double low, double high) { return std::isfinite(value) && value >= low && value <= high; }
bool validColor(double r, double g, double b) { return inRange(r, 0, 1) && inRange(g, 0, 1) && inRange(b, 0, 1); }

QColor colorOf(double r, double g, double b) { return QColor::fromRgbF(float(r), float(g), float(b)); }

template <typename Effect>
void assign(Effect& effect, const QColor& color) {
    effect.red = color.redF(), effect.green = color.greenF(), effect.blue = color.blueF();
}

bool validShadow(const ShadowEffect& s) {
    return inRange(s.angle, -360, 360) && inRange(s.distance, 0, 5000) && inRange(s.blur, 0, 500) && inRange(s.opacity, 0, 1)
        && validColor(s.red, s.green, s.blue);
}
bool validGlow(const GlowEffect& g) { return inRange(g.size, 0, 500) && inRange(g.opacity, 0, 1) && validColor(g.red, g.green, g.blue); }

// MARK: JSON, with the original's keys.

double number(const QJsonObject& json, const char* key, double fallback) {
    const QJsonValue value = json.value(QLatin1String(key));
    return value.isDouble() ? value.toDouble() : fallback;
}
bool flag(const QJsonObject& json, const char* key, bool fallback) {
    const QJsonValue value = json.value(QLatin1String(key));
    return value.isBool() ? value.toBool() : fallback;
}
template <typename Effect>
void readColor(const QJsonObject& json, Effect& e) {
    e.red = number(json, "red", e.red), e.green = number(json, "green", e.green), e.blue = number(json, "blue", e.blue);
    e.opacity = number(json, "opacity", e.opacity);
    e.enabled = flag(json, "enabled", true); // Missing in older projects means visible.
}
template <typename Effect>
void writeColor(QJsonObject& json, const Effect& e) {
    json.insert(QStringLiteral("enabled"), e.enabled);
    json.insert(QStringLiteral("red"), e.red);
    json.insert(QStringLiteral("green"), e.green);
    json.insert(QStringLiteral("blue"), e.blue);
    json.insert(QStringLiteral("opacity"), e.opacity);
}
ShadowEffect readShadow(const QJsonObject& json, ShadowEffect s) {
    readColor(json, s);
    s.angle = number(json, "angle", s.angle), s.distance = number(json, "distance", s.distance), s.blur = number(json, "blur", s.blur);
    return s;
}
QJsonObject writeShadow(const ShadowEffect& s) {
    QJsonObject json;
    writeColor(json, s);
    json.insert(QStringLiteral("angle"), s.angle);
    json.insert(QStringLiteral("distance"), s.distance);
    json.insert(QStringLiteral("blur"), s.blur);
    return json;
}
GlowEffect readGlow(const QJsonObject& json, GlowEffect g) {
    readColor(json, g);
    g.size = number(json, "size", g.size);
    return g;
}
QJsonObject writeGlow(const GlowEffect& g) {
    QJsonObject json;
    writeColor(json, g);
    json.insert(QStringLiteral("size"), g.size);
    return json;
}

ShadowEffect innerShadowDefaults() {
    ShadowEffect s;
    s.distance = 10, s.blur = 10;
    return s;
}
GlowEffect innerGlowDefaults() {
    GlowEffect g;
    g.size = 10;
    return g;
}

} // namespace

QPointF ShadowEffect::offset() const {
    const double radians = angle * pi / 180;
    // The shadow falls away from the light, and a layer's pixels count y downward.
    return QPointF(-std::cos(radians) * distance, std::sin(radians) * distance);
}

QString layerEffectName(LayerEffectKind kind) {
    switch (kind) {
    case LayerEffectKind::Stroke: return QCoreApplication::translate("LayerEffects", "Stroke");
    case LayerEffectKind::Shadow: return QCoreApplication::translate("LayerEffects", "Drop Shadow");
    case LayerEffectKind::ColorOverlay: return QCoreApplication::translate("LayerEffects", "Color Overlay");
    case LayerEffectKind::InnerShadow: return QCoreApplication::translate("LayerEffects", "Inner Shadow");
    case LayerEffectKind::OuterGlow: return QCoreApplication::translate("LayerEffects", "Outer Glow");
    case LayerEffectKind::InnerGlow: return QCoreApplication::translate("LayerEffects", "Inner Glow");
    }
    return {};
}

bool LayerEffects::isEmpty() const { return !stroke && !shadow && !colorOverlay && !innerShadow && !outerGlow && !innerGlow; }

bool LayerEffects::isValid() const {
    if (stroke && !(inRange(stroke->size, 0, StrokeEffect::maxSize) && inRange(stroke->opacity, 0, 1) && validColor(stroke->red, stroke->green, stroke->blue)))
        return false;
    if (shadow && !validShadow(*shadow)) return false;
    if (innerShadow && !validShadow(*innerShadow)) return false;
    if (colorOverlay && !(inRange(colorOverlay->opacity, 0, 1) && validColor(colorOverlay->red, colorOverlay->green, colorOverlay->blue))) return false;
    if (outerGlow && !validGlow(*outerGlow)) return false;
    if (innerGlow && !validGlow(*innerGlow)) return false;
    return true;
}

bool LayerEffects::contains(LayerEffectKind kind) const {
    switch (kind) {
    case LayerEffectKind::Stroke: return stroke.has_value();
    case LayerEffectKind::Shadow: return shadow.has_value();
    case LayerEffectKind::ColorOverlay: return colorOverlay.has_value();
    case LayerEffectKind::InnerShadow: return innerShadow.has_value();
    case LayerEffectKind::OuterGlow: return outerGlow.has_value();
    case LayerEffectKind::InnerGlow: return innerGlow.has_value();
    }
    return false;
}

bool LayerEffects::isEnabled(LayerEffectKind kind) const {
    switch (kind) {
    case LayerEffectKind::Stroke: return stroke && stroke->enabled;
    case LayerEffectKind::Shadow: return shadow && shadow->enabled;
    case LayerEffectKind::ColorOverlay: return colorOverlay && colorOverlay->enabled;
    case LayerEffectKind::InnerShadow: return innerShadow && innerShadow->enabled;
    case LayerEffectKind::OuterGlow: return outerGlow && outerGlow->enabled;
    case LayerEffectKind::InnerGlow: return innerGlow && innerGlow->enabled;
    }
    return false;
}

void LayerEffects::setEnabled(LayerEffectKind kind, bool enabled) {
    switch (kind) {
    case LayerEffectKind::Stroke: if (stroke) stroke->enabled = enabled; break;
    case LayerEffectKind::Shadow: if (shadow) shadow->enabled = enabled; break;
    case LayerEffectKind::ColorOverlay: if (colorOverlay) colorOverlay->enabled = enabled; break;
    case LayerEffectKind::InnerShadow: if (innerShadow) innerShadow->enabled = enabled; break;
    case LayerEffectKind::OuterGlow: if (outerGlow) outerGlow->enabled = enabled; break;
    case LayerEffectKind::InnerGlow: if (innerGlow) innerGlow->enabled = enabled; break;
    }
}

void LayerEffects::remove(LayerEffectKind kind) {
    switch (kind) {
    case LayerEffectKind::Stroke: stroke.reset(); break;
    case LayerEffectKind::Shadow: shadow.reset(); break;
    case LayerEffectKind::ColorOverlay: colorOverlay.reset(); break;
    case LayerEffectKind::InnerShadow: innerShadow.reset(); break;
    case LayerEffectKind::OuterGlow: outerGlow.reset(); break;
    case LayerEffectKind::InnerGlow: innerGlow.reset(); break;
    }
}

void LayerEffects::add(LayerEffectKind kind, const QColor& color) {
    if (contains(kind)) return;
    switch (kind) {
    case LayerEffectKind::Stroke: stroke = StrokeEffect{}, assign(*stroke, color); break;
    case LayerEffectKind::Shadow: shadow = ShadowEffect{}; break;
    case LayerEffectKind::ColorOverlay: colorOverlay = ColorOverlayEffect{}, assign(*colorOverlay, color); break;
    case LayerEffectKind::InnerShadow: innerShadow = innerShadowDefaults(); break;
    case LayerEffectKind::OuterGlow: outerGlow = GlowEffect{}; break;
    case LayerEffectKind::InnerGlow: innerGlow = innerGlowDefaults(); break;
    }
}

void LayerEffects::take(LayerEffectKind kind, const LayerEffects& other) {
    switch (kind) {
    case LayerEffectKind::Stroke: stroke = other.stroke; break;
    case LayerEffectKind::Shadow: shadow = other.shadow; break;
    case LayerEffectKind::ColorOverlay: colorOverlay = other.colorOverlay; break;
    case LayerEffectKind::InnerShadow: innerShadow = other.innerShadow; break;
    case LayerEffectKind::OuterGlow: outerGlow = other.outerGlow; break;
    case LayerEffectKind::InnerGlow: innerGlow = other.innerGlow; break;
    }
}

std::optional<QColor> LayerEffects::color(LayerEffectKind kind) const {
    switch (kind) {
    case LayerEffectKind::Stroke: return stroke ? std::optional(colorOf(stroke->red, stroke->green, stroke->blue)) : std::nullopt;
    case LayerEffectKind::Shadow: return shadow ? std::optional(colorOf(shadow->red, shadow->green, shadow->blue)) : std::nullopt;
    case LayerEffectKind::ColorOverlay:
        return colorOverlay ? std::optional(colorOf(colorOverlay->red, colorOverlay->green, colorOverlay->blue)) : std::nullopt;
    case LayerEffectKind::InnerShadow:
        return innerShadow ? std::optional(colorOf(innerShadow->red, innerShadow->green, innerShadow->blue)) : std::nullopt;
    case LayerEffectKind::OuterGlow: return outerGlow ? std::optional(colorOf(outerGlow->red, outerGlow->green, outerGlow->blue)) : std::nullopt;
    case LayerEffectKind::InnerGlow: return innerGlow ? std::optional(colorOf(innerGlow->red, innerGlow->green, innerGlow->blue)) : std::nullopt;
    }
    return std::nullopt;
}

void LayerEffects::setColor(LayerEffectKind kind, const QColor& color) {
    switch (kind) {
    case LayerEffectKind::Stroke: if (stroke) assign(*stroke, color); break;
    case LayerEffectKind::Shadow: if (shadow) assign(*shadow, color); break;
    case LayerEffectKind::ColorOverlay: if (colorOverlay) assign(*colorOverlay, color); break;
    case LayerEffectKind::InnerShadow: if (innerShadow) assign(*innerShadow, color); break;
    case LayerEffectKind::OuterGlow: if (outerGlow) assign(*outerGlow, color); break;
    case LayerEffectKind::InnerGlow: if (innerGlow) assign(*innerGlow, color); break;
    }
}

QList<LayerEffectKind> LayerEffects::kinds() const {
    QList<LayerEffectKind> list;
    for (int i = 0; i < layerEffectKindCount; ++i)
        if (contains(LayerEffectKind(i))) list.append(LayerEffectKind(i));
    return list;
}

LayerEffects LayerEffects::visible() const {
    LayerEffects v;
    for (LayerEffectKind kind : kinds())
        if (isEnabled(kind)) v.take(kind, *this);
    return v;
}

LayerEffects LayerEffects::scaled(double factor) const {
    LayerEffects result = *this;
    const auto scale = [factor](double& value, double limit) { value = std::min(limit, value * factor); };
    if (result.stroke) scale(result.stroke->size, 500);
    for (auto* s : {&result.shadow, &result.innerShadow})
        if (*s) scale((*s)->distance, 5000), scale((*s)->blur, 500);
    for (auto* g : {&result.outerGlow, &result.innerGlow})
        if (*g) scale((*g)->size, 500);
    return result;
}

std::optional<LayerEffects> LayerEffects::fromJson(const QJsonObject& json) {
    LayerEffects e;
    if (json.value(QStringLiteral("stroke")).isObject()) {
        const QJsonObject s = json.value(QStringLiteral("stroke")).toObject();
        StrokeEffect stroke;
        readColor(s, stroke);
        stroke.size = number(s, "size", stroke.size);
        stroke.inside = flag(s, "inside", false);
        e.stroke = stroke;
    }
    if (json.value(QStringLiteral("shadow")).isObject()) e.shadow = readShadow(json.value(QStringLiteral("shadow")).toObject(), ShadowEffect{});
    if (json.value(QStringLiteral("colorOverlay")).isObject()) {
        ColorOverlayEffect overlay;
        readColor(json.value(QStringLiteral("colorOverlay")).toObject(), overlay);
        e.colorOverlay = overlay;
    }
    if (json.value(QStringLiteral("innerShadow")).isObject())
        e.innerShadow = readShadow(json.value(QStringLiteral("innerShadow")).toObject(), innerShadowDefaults());
    if (json.value(QStringLiteral("outerGlow")).isObject()) e.outerGlow = readGlow(json.value(QStringLiteral("outerGlow")).toObject(), GlowEffect{});
    if (json.value(QStringLiteral("innerGlow")).isObject())
        e.innerGlow = readGlow(json.value(QStringLiteral("innerGlow")).toObject(), innerGlowDefaults());
    if (!e.isValid()) return std::nullopt;
    return e;
}

QJsonObject LayerEffects::toJson() const {
    QJsonObject json;
    if (stroke) {
        QJsonObject s;
        writeColor(s, *stroke);
        s.insert(QStringLiteral("size"), stroke->size);
        s.insert(QStringLiteral("inside"), stroke->inside);
        json.insert(QStringLiteral("stroke"), s);
    }
    if (shadow) json.insert(QStringLiteral("shadow"), writeShadow(*shadow));
    if (colorOverlay) {
        QJsonObject o;
        writeColor(o, *colorOverlay);
        json.insert(QStringLiteral("colorOverlay"), o);
    }
    if (innerShadow) json.insert(QStringLiteral("innerShadow"), writeShadow(*innerShadow));
    if (outerGlow) json.insert(QStringLiteral("outerGlow"), writeGlow(*outerGlow));
    if (innerGlow) json.insert(QStringLiteral("innerGlow"), writeGlow(*innerGlow));
    return json;
}

LayerEffects layerEffects(const Layer& layer) {
    const QJsonValue value = layer.extra.value(QStringLiteral("effects"));
    if (!value.isObject()) return {};
    return LayerEffects::fromJson(value.toObject()).value_or(LayerEffects{});
}

void setLayerEffects(Layer& layer, const LayerEffects& effects) {
    if (effects.isEmpty()) layer.extra.remove(QStringLiteral("effects"));
    else layer.extra.insert(QStringLiteral("effects"), effects.toJson());
}

// MARK: - The renderer

namespace {

using Plane = std::vector<float>; // One value a pixel, 0–1, row by row.

struct Canvas {
    int width = 0, height = 0;
    Plane at(float value = 0) const { return Plane(size_t(width) * size_t(height), value); }
};

// Box blur of a plane along rows or columns, edges clamped (the original clamps to the extent before blurring).
void boxPass(Plane& plane, int width, int height, int radius, bool rows) {
    if (radius <= 0) return;
    const int length = rows ? width : height, lines = rows ? height : width;
    const size_t step = rows ? 1 : size_t(width);
    std::vector<float> line(static_cast<size_t>(length));
    const float scale = 1.0f / float(radius * 2 + 1);
    for (int l = 0; l < lines; ++l) {
        float* base = plane.data() + (rows ? size_t(l) * size_t(width) : size_t(l));
        for (int i = 0; i < length; ++i) line[size_t(i)] = base[size_t(i) * step];
        const auto sample = [&](int i) { return line[size_t(std::clamp(i, 0, length - 1))]; };
        double sum = 0;
        for (int i = -radius; i <= radius; ++i) sum += sample(i);
        for (int i = 0; i < length; ++i) {
            base[size_t(i) * step] = float(sum) * scale;
            sum += sample(i + radius + 1) - sample(i - radius);
        }
    }
}

// A Gaussian of `sigma` as three box blurs (Kovesi's widths), which cost the same whatever the blur.
void gaussian(Plane& plane, int width, int height, double sigma) {
    if (sigma <= 0.25) return;
    constexpr int passes = 3;
    const double ideal = std::sqrt(12 * sigma * sigma / passes + 1);
    int lower = int(std::floor(ideal));
    if (lower % 2 == 0) --lower;
    const int upper = lower + 2;
    const double m = std::round((12 * sigma * sigma - passes * lower * lower - 4 * passes * lower - 3 * passes) / (-4 * lower - 4));
    for (int i = 0; i < passes; ++i) {
        const int size = i < m ? lower : upper;
        boxPass(plane, width, height, (size - 1) / 2, true);
        boxPass(plane, width, height, (size - 1) / 2, false);
    }
}

// The shape's own alpha, placed in the bigger canvas at `topLeft` (fractional, sampled smoothly) and softened.
Plane coverage(const QImage& alpha, const Canvas& canvas, QPointF topLeft, double blur) {
    QImage placed(canvas.width, canvas.height, QImage::Format_Alpha8);
    placed.fill(0);
    {
        QPainter painter(&placed);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawImage(topLeft, alpha);
    }
    Plane plane = canvas.at();
    for (int y = 0; y < canvas.height; ++y) {
        const uchar* row = placed.constScanLine(y);
        float* out = plane.data() + size_t(y) * size_t(canvas.width);
        for (int x = 0; x < canvas.width; ++x) out[x] = row[x] / 255.0f;
    }
    if (blur > 0) gaussian(plane, canvas.width, canvas.height, blur / 2);
    return plane;
}

// For each pixel, how far it is from the nearest pixel on the other side of the shape's edge: from the shape for an
// outside stroke, from what's around it for an inside one (where past the image's edge also counts). Pixels at least
// half covered are the shape. A row pass then a column pass (Felzenszwalb and Huttenlocher).
Plane edgeDistances(const Plane& levels, int width, int height, bool inside, int limit) {
    const int cap = limit + 1;
    const float far = float(cap) * float(cap);
    Plane squared(levels.size(), far);
    for (int row = 0; row < height; ++row) {
        const size_t base = size_t(row) * size_t(width);
        const auto isTarget = [&](int x) { return (levels[base + size_t(x)] >= 0.5f) != inside; };
        long last = inside ? -1 : std::numeric_limits<int>::min() / 2;
        for (int x = 0; x < width; ++x) {
            if (isTarget(x)) last = x;
            const long gap = std::min<long>(cap, x - last);
            squared[base + size_t(x)] = float(gap * gap);
        }
        last = inside ? width : std::numeric_limits<int>::max() / 2;
        for (int x = width - 1; x >= 0; --x) {
            if (isTarget(x)) last = x;
            const long gap = std::min<long>(cap, last - x);
            squared[base + size_t(x)] = std::min(squared[base + size_t(x)], float(gap * gap));
        }
    }
    std::vector<float> column(static_cast<size_t>(height)), bounds(static_cast<size_t>(height) + 1);
    std::vector<int> lowest(static_cast<size_t>(height));
    Plane result(levels.size());
    for (int x = 0; x < width; ++x) {
        for (int y = 0; y < height; ++y) column[size_t(y)] = squared[size_t(y) * size_t(width) + size_t(x)];
        int count = 0;
        lowest[0] = 0;
        bounds[0] = -std::numeric_limits<float>::infinity();
        bounds[1] = std::numeric_limits<float>::infinity();
        const auto crossing = [&](int q, int p) { return ((column[size_t(q)] - column[size_t(p)]) / float(q - p) + float(q + p)) / 2; };
        for (int q = 1; q < height; ++q) {
            float crossesAt = crossing(q, lowest[size_t(count)]);
            while (crossesAt <= bounds[size_t(count)]) {
                --count;
                crossesAt = crossing(q, lowest[size_t(count)]);
            }
            ++count;
            lowest[size_t(count)] = q;
            bounds[size_t(count)] = crossesAt;
            bounds[size_t(count) + 1] = std::numeric_limits<float>::infinity();
        }
        count = 0;
        for (int y = 0; y < height; ++y) {
            while (bounds[size_t(count) + 1] < float(y)) ++count;
            const int p = lowest[size_t(count)];
            float distance = float((y - p) * (y - p)) + column[size_t(p)];
            if (inside) distance = std::min({distance, float((y + 1) * (y + 1)), float((height - y) * (height - y))});
            result[size_t(y) * size_t(width) + size_t(x)] = std::sqrt(distance);
        }
    }
    return result;
}

// Where a stroke lands: the shape grown (or shrunk) by its size, less the shape itself, the reach round.
Plane strokeCoverage(const Plane& shape, const Canvas& canvas, const StrokeEffect& stroke) {
    const float reach = float(stroke.size);
    const Plane distances = edgeDistances(shape, canvas.width, canvas.height, stroke.inside, int(std::ceil(reach)) + 2);
    Plane levels(shape.size());
    for (size_t i = 0; i < shape.size(); ++i) {
        const float reached = std::clamp(reach + 1 - distances[i], 0.0f, 1.0f);
        levels[i] = stroke.inside ? std::max(0.0f, shape[i] - (1 - reached)) : std::max(0.0f, reached - shape[i]);
    }
    return levels;
}

// Source-over a flat color at `alpha` × coverage.
void fill(QImage& target, double r, double g, double b, double alpha, const Plane& amount) {
    for (int y = 0; y < target.height(); ++y) {
        QRgb* row = reinterpret_cast<QRgb*>(target.scanLine(y));
        const float* a = amount.data() + size_t(y) * size_t(target.width());
        for (int x = 0; x < target.width(); ++x) {
            const double s = std::clamp(double(a[x]) * alpha, 0.0, 1.0);
            if (s <= 0) continue;
            const QRgb d = row[x];
            const auto mix = [s](double source, int dest) { return int(std::lround(source * 255 * s + dest * (1 - s))); };
            row[x] = qRgba(mix(r, qRed(d)), mix(g, qGreen(d)), mix(b, qBlue(d)), int(std::lround(255 * s + qAlpha(d) * (1 - s))));
        }
    }
}

// Moves the pixels' color toward a color by `alpha`, scaled by `amount` where given, keeping their alpha
// (source-atop): a half-transparent pixel takes the color fully.
void recolor(QImage& layer, double r, double g, double b, double alpha, const Plane* amount) {
    for (int y = 0; y < layer.height(); ++y) {
        QRgb* row = reinterpret_cast<QRgb*>(layer.scanLine(y));
        for (int x = 0; x < layer.width(); ++x) {
            const QRgb d = row[x];
            const int a = qAlpha(d);
            if (a == 0) continue;
            const double t = std::clamp(alpha * (amount ? double((*amount)[size_t(y) * size_t(layer.width()) + size_t(x)]) : 1.0), 0.0, 1.0);
            if (t <= 0) continue;
            const auto mix = [t, a](double source, int dest) { return std::min(a, int(std::lround(source * a * t + dest * (1 - t)))); };
            row[x] = qRgba(mix(r, qRed(d)), mix(g, qGreen(d)), mix(b, qBlue(d)), a);
        }
    }
}

// Source-over of a premultiplied image onto another of the same size.
void over(QImage& target, const QImage& source) {
    QPainter painter(&target);
    painter.drawImage(0, 0, source);
}

} // namespace

double LayerEffectsRenderer::margin(const LayerEffects& all) {
    const LayerEffects effects = all.visible();
    double margin = 0;
    if (effects.stroke && !effects.stroke->inside) margin = std::max(margin, effects.stroke->size);
    if (effects.shadow) margin = std::max(margin, effects.shadow->distance + effects.shadow->blur * 3);
    if (effects.outerGlow) margin = std::max(margin, effects.outerGlow->size * 3);
    return std::ceil(margin) + 2;
}

LayerEffectsRenderer::Rendered LayerEffectsRenderer::render(const QImage& source, const QImage& mask, const LayerEffects& all) {
    const LayerEffects effects = all.visible();
    if (source.isNull() || effects.isEmpty() || !effects.isValid()) return {};
    const int inset = int(margin(effects));
    const Canvas canvas{source.width() + inset * 2, source.height() + inset * 2};
    if (qint64(canvas.width) * canvas.height > DocumentLimits::maxSurfacePixels) return {};
    // The layer as it is shown: its pixels through its mask.
    QImage shown = source.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    if (!mask.isNull()) {
        QImage alpha(mask.size(), QImage::Format_Alpha8);
        const QImage gray = mask.convertToFormat(QImage::Format_Grayscale8);
        for (int y = 0; y < gray.height(); ++y) std::copy_n(gray.constScanLine(y), gray.width(), alpha.scanLine(y));
        QPainter painter(&shown);
        painter.setCompositionMode(QPainter::CompositionMode_DestinationIn);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawImage(QRectF(QPointF(0, 0), QSizeF(shown.size())), alpha);
    }
    const QImage alpha = shown.convertToFormat(QImage::Format_Alpha8);
    const QPointF at(inset, inset);
    QImage result(canvas.width, canvas.height, QImage::Format_ARGB32_Premultiplied);
    result.fill(Qt::transparent);
    if (const auto& shadow = effects.shadow; shadow && shadow->opacity > 0)
        fill(result, shadow->red, shadow->green, shadow->blue, shadow->opacity, coverage(alpha, canvas, at + shadow->offset(), shadow->blur));
    const Plane shape = coverage(alpha, canvas, at, 0);
    if (const auto& glow = effects.outerGlow; glow && glow->opacity > 0) {
        // Softened all round, the shape's own inside left out.
        Plane soft = coverage(alpha, canvas, at, glow->size);
        for (size_t i = 0; i < soft.size(); ++i) soft[i] = std::clamp(soft[i] * (1 - shape[i]), 0.0f, 1.0f);
        fill(result, glow->red, glow->green, glow->blue, glow->opacity, soft);
    }
    // An outside stroke sits behind the layer's own pixels; an inside one is drawn over them.
    const std::optional<StrokeEffect> stroke =
        effects.stroke && effects.stroke->size > 0 && effects.stroke->opacity > 0 ? effects.stroke : std::nullopt;
    const auto drawStroke = [&] { fill(result, stroke->red, stroke->green, stroke->blue, stroke->opacity, strokeCoverage(shape, canvas, *stroke)); };
    if (stroke && !stroke->inside) drawStroke();
    // The layer's own pixels, recolored by a color overlay, then an inner glow and an inner shadow, each keeping the
    // pixels' alpha as Photoshop's do.
    QImage layer(canvas.width, canvas.height, QImage::Format_ARGB32_Premultiplied);
    layer.fill(Qt::transparent);
    {
        QPainter painter(&layer);
        painter.setCompositionMode(QPainter::CompositionMode_Source);
        painter.drawImage(at, shown);
    }
    if (const auto& overlay = effects.colorOverlay; overlay && overlay->opacity > 0)
        recolor(layer, overlay->red, overlay->green, overlay->blue, overlay->opacity, nullptr);
    if (const auto& glow = effects.innerGlow; glow && glow->opacity > 0) {
        // Strongest at the layer's edges, fading inward.
        Plane inside = coverage(alpha, canvas, at, glow->size);
        for (float& v : inside) v = std::clamp(1 - v, 0.0f, 1.0f);
        recolor(layer, glow->red, glow->green, glow->blue, glow->opacity, &inside);
    }
    if (const auto& inner = effects.innerShadow; inner && inner->opacity > 0) {
        // What lies outside the layer, moved and softened.
        Plane inside = coverage(alpha, canvas, at + inner->offset(), inner->blur);
        for (float& v : inside) v = std::clamp(1 - v, 0.0f, 1.0f);
        recolor(layer, inner->red, inner->green, inner->blue, inner->opacity, &inside);
    }
    over(result, layer);
    if (stroke && stroke->inside) drawStroke();
    return {result, inset};
}

namespace {

struct CacheEntry {
    qint64 image = 0, mask = 0;
    LayerEffects effects;
    LayerEffectsRenderer::Rendered rendered;
};

QMutex cacheLock;
QList<CacheEntry> cache;

} // namespace

LayerEffectsRenderer::Rendered LayerEffectsRenderer::cached(const QImage& image, const QImage& mask, const LayerEffects& all) {
    const LayerEffects effects = all.visible();
    if (image.isNull() || effects.isEmpty()) return {};
    const qint64 imageKey = image.cacheKey(), maskKey = mask.isNull() ? 0 : mask.cacheKey();
    {
        QMutexLocker lock(&cacheLock);
        for (const CacheEntry& entry : cache)
            if (entry.image == imageKey && entry.mask == maskKey && entry.effects == effects) return entry.rendered;
    }
    Rendered made = render(image, mask, effects);
    if (made.image.isNull()) return made;
    QMutexLocker lock(&cacheLock);
    // The last few, within 64 MB.
    constexpr qint64 budget = 64LL * 1024 * 1024;
    if (made.image.sizeInBytes() <= budget) {
        cache.append({imageKey, maskKey, effects, made});
        qint64 total = 0;
        for (const CacheEntry& entry : cache) total += entry.rendered.image.sizeInBytes();
        while (cache.size() > 8 || total > budget) {
            total -= cache.first().rendered.image.sizeInBytes();
            cache.removeFirst();
        }
    }
    return made;
}

LayerTransform LayerEffectsRenderer::placed(const LayerTransform& transform, QSize pixels, int inset) {
    if (inset <= 0 || pixels.isEmpty()) return transform;
    LayerTransform grown = transform;
    const QPointF center = transform.center();
    grown.size = QSizeF(transform.size.width() * (pixels.width() + inset * 2) / pixels.width(),
                        transform.size.height() * (pixels.height() + inset * 2) / pixels.height());
    grown.origin = center - QPointF(grown.size.width() / 2, grown.size.height() / 2);
    return grown;
}

} // namespace pe
