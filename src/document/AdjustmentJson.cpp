#include "document/AdjustmentJson.h"

#include <QJsonArray>
#include <cmath>

namespace pe::AdjustmentJson {

namespace {

const QString channelNames[] = {QStringLiteral("RGB"), QStringLiteral("Red"), QStringLiteral("Green"), QStringLiteral("Blue")};
const QString rangeNames[] = {QStringLiteral("Master"), QStringLiteral("Reds"),  QStringLiteral("Yellows"), QStringLiteral("Greens"),
                              QStringLiteral("Cyans"),  QStringLiteral("Blues"), QStringLiteral("Magentas")};

double number(const QJsonObject& object, const char* key, double fallback) {
    const QJsonValue value = object.value(QLatin1String(key));
    return value.isDouble() ? value.toDouble() : fallback;
}

bool flag(const QJsonObject& object, const char* key, bool fallback) {
    const QJsonValue value = object.value(QLatin1String(key));
    return value.isBool() ? value.toBool() : fallback;
}

LevelsChannel channelNamed(const QString& name) {
    for (int i = 0; i < 4; ++i)
        if (channelNames[i] == name) return LevelsChannel(i);
    return LevelsChannel::RGB;
}

std::optional<int> rangeNamed(const QString& name) {
    for (int i = 0; i < 7; ++i)
        if (rangeNames[i] == name) return i;
    return std::nullopt;
}

QColor colorFrom(const QJsonValue& value, QColor fallback) {
    if (!value.isObject()) return fallback;
    const QJsonObject o = value.toObject();
    return QColor::fromRgbF(float(number(o, "red", fallback.redF())), float(number(o, "green", fallback.greenF())),
                            float(number(o, "blue", fallback.blueF())));
}

// A CGPoint as Swift's Codable writes it: [x, y].
std::optional<QPointF> pointFrom(const QJsonValue& value) {
    const QJsonArray pair = value.toArray();
    if (pair.size() != 2 || !pair[0].isDouble() || !pair[1].isDouble()) return std::nullopt;
    return QPointF(pair[0].toDouble(), pair[1].toDouble());
}

QJsonValue pointJson(const std::optional<QPointF>& point) {
    if (!point) return QJsonValue(QJsonValue::Undefined);
    return QJsonArray{point->x(), point->y()};
}

QJsonObject colorJson(const QColor& color) {
    return {{QStringLiteral("red"), color.redF()}, {QStringLiteral("green"), color.greenF()}, {QStringLiteral("blue"), color.blueF()}};
}

// Swift writes a dictionary keyed by an enum as a flat array of key, value, key, value; a keyed object is read too.
template <typename Read>
void readDictionary(const QJsonValue& value, Read read) {
    if (value.isArray()) {
        const QJsonArray array = value.toArray();
        for (int i = 0; i + 1 < array.size(); i += 2)
            if (const auto key = rangeNamed(array[i].toString())) read(*key, array[i + 1].toObject());
    } else if (value.isObject()) {
        const QJsonObject object = value.toObject();
        for (auto it = object.begin(); it != object.end(); ++it)
            if (const auto key = rangeNamed(it.key())) read(*key, it.value().toObject());
    }
}

bool finite(double value) { return std::isfinite(value); }

QJsonObject levelsJson(const LevelsSettings& levels) {
    QJsonArray ranges;
    for (const LevelRange& r : levels.ranges)
        ranges.append(QJsonObject{{QStringLiteral("black"), r.black}, {QStringLiteral("gamma"), r.gamma}, {QStringLiteral("white"), r.white},
                                  {QStringLiteral("outputBlack"), r.outputBlack}, {QStringLiteral("outputWhite"), r.outputWhite}});
    return {{QStringLiteral("channel"), channelNames[int(levels.channel)]}, {QStringLiteral("ranges"), ranges}};
}

QJsonObject curvesJson(const CurvesSettings& curves) {
    QJsonArray channels;
    for (const QList<CurvePoint>& points : curves.channels) {
        QJsonArray list;
        for (const CurvePoint& p : points) list.append(QJsonObject{{QStringLiteral("x"), p.x}, {QStringLiteral("y"), p.y}});
        channels.append(list);
    }
    return {{QStringLiteral("channel"), channelNames[int(curves.channel)]}, {QStringLiteral("channels"), channels}};
}

} // namespace

QString kindName(AdjustmentKind kind) {
    switch (kind) {
    case AdjustmentKind::Curves: return QStringLiteral("Curves");
    case AdjustmentKind::Levels: return QStringLiteral("Levels");
    case AdjustmentKind::HueSaturation: return QStringLiteral("Hue/Saturation");
    case AdjustmentKind::BlackWhite: return QStringLiteral("Black & White");
    case AdjustmentKind::ColorBalance: return QStringLiteral("Color Balance");
    case AdjustmentKind::Exposure: return QStringLiteral("Exposure");
    case AdjustmentKind::GradientMap: return QStringLiteral("Gradient Map");
    case AdjustmentKind::Grain: return QStringLiteral("Grain");
    case AdjustmentKind::Invert: return QStringLiteral("Invert");
    case AdjustmentKind::GaussianBlur: return QStringLiteral("Gaussian Blur");
    case AdjustmentKind::MotionBlur: return QStringLiteral("Motion Blur");
    case AdjustmentKind::Sharpen: return QStringLiteral("Sharpen");
    case AdjustmentKind::AddNoise: return QStringLiteral("Add Noise");
    case AdjustmentKind::Vignette: return QStringLiteral("Vignette");
    case AdjustmentKind::BloomGlow: return QStringLiteral("Bloom / Glow");
    case AdjustmentKind::TonalContrast: return QStringLiteral("Tonal Contrast");
    case AdjustmentKind::ReduceNoise: return QStringLiteral("Reduce Noise");
    case AdjustmentKind::ProgressiveBlur: return QStringLiteral("Progressive Blur");
    case AdjustmentKind::RGBSplit: return QStringLiteral("RGB Split");
    case AdjustmentKind::LensEffects: return QStringLiteral("Lens Effects");
    case AdjustmentKind::Dither: return QStringLiteral("Dither");
    case AdjustmentKind::Scanlines: return QStringLiteral("Scanlines");
    case AdjustmentKind::LensCorrection: return QStringLiteral("Lens Correction");
    case AdjustmentKind::VolumetricLight: return QStringLiteral("Volumetric Light");
    case AdjustmentKind::RimLight: return QStringLiteral("Rim Light");
    case AdjustmentKind::CameraRaw: return QStringLiteral("Camera Raw Filter");
    case AdjustmentKind::RemoveBackground: return QStringLiteral("Remove Background");
    case AdjustmentKind::ContentAwareFill: return QStringLiteral("Content-Aware Fill");
    }
    return {};
}

std::optional<AdjustmentKind> kindNamed(const QString& name) {
    for (int i = 0; i <= int(lastLayerKind); ++i)
        if (kindName(AdjustmentKind(i)) == name) return AdjustmentKind(i);
    return std::nullopt;
}

std::optional<AdjustmentSettings> decode(const QJsonObject& record) {
    const auto kind = kindNamed(record.value(QStringLiteral("kind")).toString());
    if (!kind) return std::nullopt;
    AdjustmentSettings s;
    s.kind = *kind;

    // Hue/Saturation: the range-aware settings, or the plain master values of projects from before them.
    if (const QJsonValue hsv = record.value(QStringLiteral("hsvSettings")); hsv.isObject()) {
        const QJsonObject o = hsv.toObject();
        HueSaturationSettings& h = s.hueSaturation;
        h.range = ColorRange(rangeNamed(o.value(QStringLiteral("range")).toString()).value_or(0));
        h.colorize = flag(o, "colorize", false);
        h.invertRange = flag(o, "invertRange", false);
        readDictionary(o.value(QStringLiteral("adjustments")), [&](int key, const QJsonObject& value) {
            h.adjustments[key] = RangeAdjustment{number(value, "hue", 0), number(value, "saturation", 0), number(value, "lightness", 0)};
        });
        readDictionary(o.value(QStringLiteral("bands")), [&](int key, const QJsonObject& value) {
            const HueBand fallback = HueBand::defaultBand(ColorRange(key));
            h.bands[size_t(key)] = HueBand{number(value, "falloffStart", fallback.falloffStart), number(value, "rangeStart", fallback.rangeStart),
                                           number(value, "rangeEnd", fallback.rangeEnd), number(value, "falloffEnd", fallback.falloffEnd)};
        });
    } else {
        s.hueSaturation.colorize = flag(record, "colorize", false);
        s.hueSaturation.adjustments[int(ColorRange::Master)] =
            RangeAdjustment{number(record, "hue", 0), number(record, "saturation", 0), number(record, "lightness", 0)};
    }
    for (const RangeAdjustment& a : s.hueSaturation.adjustments)
        if (!finite(a.hue) || std::abs(a.hue) > 360 || !finite(a.saturation) || std::abs(a.saturation) > 100 || !finite(a.lightness)
            || std::abs(a.lightness) > 100)
            return std::nullopt;

    if (const QJsonValue levels = record.value(QStringLiteral("levels")); levels.isObject()) {
        const QJsonObject o = levels.toObject();
        s.levels.channel = channelNamed(o.value(QStringLiteral("channel")).toString());
        const QJsonArray ranges = o.value(QStringLiteral("ranges")).toArray();
        if (ranges.size() == 4)
            for (int i = 0; i < 4; ++i) {
                const QJsonObject r = ranges[i].toObject();
                LevelRange range{number(r, "black", 0), number(r, "gamma", 1), number(r, "white", 255), number(r, "outputBlack", 0),
                                 number(r, "outputWhite", 255)};
                if (!(range == range.normalized())) return std::nullopt;
                s.levels.ranges[size_t(i)] = range;
            }
    }
    if (const QJsonValue curves = record.value(QStringLiteral("curves")); curves.isObject()) {
        const QJsonObject o = curves.toObject();
        s.curves.channel = channelNamed(o.value(QStringLiteral("channel")).toString());
        const QJsonArray channels = o.value(QStringLiteral("channels")).toArray();
        if (channels.size() == 4)
            for (int c = 0; c < 4; ++c) {
                QList<CurvePoint> points;
                for (const QJsonValue& p : channels[c].toArray())
                    points.append(CurvePoint{number(p.toObject(), "x", NAN), number(p.toObject(), "y", NAN)});
                s.curves.channels[size_t(c)] = points;
            }
        if (!s.curves.isValid()) return std::nullopt;
    }
    if (const QJsonValue e = record.value(QStringLiteral("exposureSettings")); e.isObject()) {
        const QJsonObject o = e.toObject();
        s.exposure = ExposureSettings{number(o, "exposure", 0), number(o, "offset", 0), number(o, "gamma", 1)};
        if (!s.exposure.isValid()) return std::nullopt;
    }
    if (const QJsonValue g = record.value(QStringLiteral("gradientMapSettings")); g.isObject()) {
        const QJsonObject o = g.toObject();
        s.gradientMap.shadows = colorFrom(o.value(QStringLiteral("shadows")), Qt::black);
        s.gradientMap.highlights = colorFrom(o.value(QStringLiteral("highlights")), Qt::white);
        s.gradientMap.reversed = flag(o, "reversed", false);
    }
    if (const QJsonValue g = record.value(QStringLiteral("grainSettings")); g.isObject()) {
        const QJsonObject o = g.toObject();
        s.grain.amount = number(o, "amount", 25);
        s.grain.size = number(o, "size", 1.5);
        s.grain.roughness = number(o, "roughness", 50);
        s.grain.seed = quint32(std::max(0.0, std::min(4294967295.0, number(o, "seed", 0))));
        if (!s.grain.isValid()) return std::nullopt;
    }
    if (const QJsonValue b = record.value(QStringLiteral("blackWhiteSettings")); b.isObject()) {
        const QJsonObject o = b.toObject();
        BlackWhiteSettings& w = s.blackWhite;
        w.reds = number(o, "reds", 40);
        w.yellows = number(o, "yellows", 60);
        w.greens = number(o, "greens", 40);
        w.cyans = number(o, "cyans", 60);
        w.blues = number(o, "blues", 20);
        w.magentas = number(o, "magentas", 80);
        w.tint = flag(o, "tint", false);
        w.tintHue = number(o, "tintHue", 40);
        w.tintSaturation = number(o, "tintSaturation", 20);
        if (!w.isValid()) return std::nullopt;
    }
    if (const QJsonValue c = record.value(QStringLiteral("colorBalanceSettings")); c.isObject()) {
        const QJsonObject o = c.toObject();
        ColorBalanceSettings& b = s.colorBalance;
        b.shadows = {number(o, "shadowCyanRed", 0), number(o, "shadowMagentaGreen", 0), number(o, "shadowYellowBlue", 0)};
        b.midtones = {number(o, "midCyanRed", 0), number(o, "midMagentaGreen", 0), number(o, "midYellowBlue", 0)};
        b.highlights = {number(o, "highlightCyanRed", 0), number(o, "highlightMagentaGreen", 0), number(o, "highlightYellowBlue", 0)};
        b.preserveLuminosity = flag(o, "preserveLuminosity", true);
        if (!b.isValid()) return std::nullopt;
    }

    // The filters' settings: the first three as plain optional fields, the rest in filterLayerSettings (version 18).
    FilterSettings& f = s.filter;
    f.radius = number(record, "blurRadius", 10);
    f.angle = number(record, "motionAngle", 0);
    f.distance = number(record, "motionDistance", 10);
    f.amount = number(record, "noiseAmount", 10);
    f.gaussian = flag(record, "noiseGaussian", false);
    f.monochromatic = flag(record, "noiseMonochromatic", false);
    f.noiseSeed = quint32(std::max(0.0, std::min(4294967295.0, number(record, "noiseSeed", 0))));
    if (const QJsonValue value = record.value(QStringLiteral("filterLayerSettings")); value.isObject()) {
        const QJsonObject o = value.toObject();
        f.bloomAmount = number(o, "bloomAmount", 40);
        f.bloomRadius = number(o, "bloomRadius", 24);
        f.progressiveFrom = number(o, "progressiveFrom", 0);
        f.progressiveTo = number(o, "progressiveTo", 20);
        f.progressiveStart = pointFrom(o.value(QStringLiteral("progressiveStart")));
        f.progressiveEnd = pointFrom(o.value(QStringLiteral("progressiveEnd")));
        f.progressiveRadial = flag(o, "progressiveRadial", false);
        f.progressiveInverted = flag(o, "progressiveInverted", false);
        f.rgbSplitDistance = number(o, "rgbSplitDistance", 10);
        f.rgbSplitBlur = number(o, "rgbSplitBlur", 0);
        f.rgbSplitAngle = number(o, "rgbSplitAngle", 0);
        f.rgbSplitRadial = flag(o, "rgbSplitRadial", false);
        f.rgbSplitCenter = pointFrom(o.value(QStringLiteral("rgbSplitCenter")));
        f.rgbSplitReach = number(o, "rgbSplitReach", 1000);
        if (const QJsonValue v = o.value(QStringLiteral("vignette")); v.isObject()) {
            const QJsonObject n = v.toObject();
            f.vignetteAmount = number(n, "amount", 35);
            f.vignetteColor = colorFrom(n.value(QStringLiteral("color")), Qt::black);
            f.vignetteMidpoint = number(n, "midpoint", 50);
            f.vignetteRoundness = number(n, "roundness", 100);
            f.vignetteFeather = number(n, "feather", 60);
            f.vignetteHighlights = number(n, "highlights", 25);
        }
        if (const QJsonValue v = o.value(QStringLiteral("tonal")); v.isObject()) {
            const QJsonObject n = v.toObject();
            f.tonalAmount = number(n, "amount", 50);
            f.tonalRadius = number(n, "radius", 16);
            f.tonalShadows = number(n, "shadows", 40);
            f.tonalMidtones = number(n, "midtones", 60);
            f.tonalHighlights = number(n, "highlights", 30);
        }
        if (const QJsonValue v = o.value(QStringLiteral("sharpen")); v.isObject()) {
            const QJsonObject n = v.toObject();
            f.sharpenAmount = number(n, "amount", 100);
            f.sharpenRadius = number(n, "radius", 1);
        }
        if (const QJsonValue v = o.value(QStringLiteral("reduceNoise")); v.isObject()) {
            const QJsonObject n = v.toObject();
            f.reduceNoiseLuminance = number(n, "strength", 50);
            f.reduceNoiseDetail = number(n, "details", 50);
            f.reduceNoiseColor = number(n, "color", 50);
        }
        if (const QJsonValue v = o.value(QStringLiteral("lens")); v.isObject()) {
            const QJsonObject n = v.toObject();
            LensEffectSettings& l = f.lens;
            const QString effect = n.value(QStringLiteral("effect")).toString(lensEffectName(l.effect));
            bool known = false;
            for (int i = 0; i <= int(LensEffect::Bokeh); ++i)
                if (lensEffectName(LensEffect(i)) == effect) l.effect = LensEffect(i), known = true;
            if (!known) return std::nullopt;
            const QString shape = n.value(QStringLiteral("bokehShape")).toString(bokehShapeName(l.bokehShape));
            known = false;
            for (int i = 0; i <= int(BokehShape::CatsEye); ++i)
                if (bokehShapeName(BokehShape(i)) == shape) l.bokehShape = BokehShape(i), known = true;
            if (!known) return std::nullopt;
            const LensEffectSettings base;
            l.threshold = number(n, "threshold", base.threshold);
            l.flareAmount = number(n, "flareAmount", base.flareAmount);
            l.flareLength = number(n, "flareLength", base.flareLength);
            l.flareBlue = number(n, "flareBlue", base.flareBlue);
            l.starAmount = number(n, "starAmount", base.starAmount);
            l.starLength = number(n, "starLength", base.starLength);
            l.starPoints = int(number(n, "starPoints", base.starPoints));
            l.starAngle = number(n, "starAngle", base.starAngle);
            l.mistStrength = number(n, "mistStrength", base.mistStrength);
            l.mistSize = number(n, "mistSize", base.mistSize);
            l.prismAmount = number(n, "prismAmount", base.prismAmount);
            l.prismCopies = number(n, "prismCopies", base.prismCopies);
            l.prismOffset = number(n, "prismOffset", base.prismOffset);
            l.prismAngle = number(n, "prismAngle", base.prismAngle);
            l.prismBothWays = flag(n, "prismBothWays", base.prismBothWays);
            l.prismBlur = number(n, "prismBlur", base.prismBlur);
            l.prismFringe = number(n, "prismFringe", base.prismFringe);
            l.bokehRadius = number(n, "bokehRadius", base.bokehRadius);
            l.bokehBrightness = number(n, "bokehBrightness", base.bokehBrightness);
            l.bokehRing = number(n, "bokehRing", base.bokehRing);
        }
    }
    // Out of range is a damaged record, as the original reads it (LayerAdjustment.invalidField).
    FilterSettings checked = f;
    checked.vignetteColor = f.vignetteColor.toRgb();
    if (!(checked == checked.normalized())) return std::nullopt;
    return s;
}

QJsonObject encode(const AdjustmentSettings& s, QJsonObject record) {
    record.insert(QStringLiteral("kind"), kindName(s.kind));
    switch (s.kind) {
    case AdjustmentKind::HueSaturation: {
        const HueSaturationSettings& h = s.hueSaturation;
        QJsonArray adjustments, bands;
        for (auto it = h.adjustments.cbegin(); it != h.adjustments.cend(); ++it) {
            adjustments.append(rangeNames[it.key()]);
            adjustments.append(QJsonObject{{QStringLiteral("hue"), it.value().hue},
                                           {QStringLiteral("saturation"), it.value().saturation},
                                           {QStringLiteral("lightness"), it.value().lightness}});
        }
        for (int i = 0; i < 7; ++i) {
            const HueBand& band = h.bands[size_t(i)];
            bands.append(rangeNames[i]);
            bands.append(QJsonObject{{QStringLiteral("falloffStart"), band.falloffStart}, {QStringLiteral("rangeStart"), band.rangeStart},
                                     {QStringLiteral("rangeEnd"), band.rangeEnd}, {QStringLiteral("falloffEnd"), band.falloffEnd}});
        }
        record.insert(QStringLiteral("hsvSettings"), QJsonObject{{QStringLiteral("range"), rangeNames[int(h.range)]},
                                                                 {QStringLiteral("colorize"), h.colorize},
                                                                 {QStringLiteral("invertRange"), h.invertRange},
                                                                 {QStringLiteral("adjustments"), adjustments},
                                                                 {QStringLiteral("bands"), bands}});
        // The plain values older readers go by: Master's.
        const RangeAdjustment master = h.adjustments.value(int(ColorRange::Master));
        record.insert(QStringLiteral("hue"), master.hue);
        record.insert(QStringLiteral("saturation"), master.saturation);
        record.insert(QStringLiteral("lightness"), master.lightness);
        record.insert(QStringLiteral("colorize"), h.colorize);
        break;
    }
    case AdjustmentKind::Levels: record.insert(QStringLiteral("levels"), levelsJson(s.levels)); break;
    case AdjustmentKind::Curves: record.insert(QStringLiteral("curves"), curvesJson(s.curves)); break;
    case AdjustmentKind::Exposure:
        record.insert(QStringLiteral("exposureSettings"), QJsonObject{{QStringLiteral("exposure"), s.exposure.exposure},
                                                                      {QStringLiteral("offset"), s.exposure.offset},
                                                                      {QStringLiteral("gamma"), s.exposure.gamma}});
        break;
    case AdjustmentKind::GradientMap:
        record.insert(QStringLiteral("gradientMapSettings"), QJsonObject{{QStringLiteral("shadows"), colorJson(s.gradientMap.shadows)},
                                                                         {QStringLiteral("highlights"), colorJson(s.gradientMap.highlights)},
                                                                         {QStringLiteral("reversed"), s.gradientMap.reversed}});
        break;
    case AdjustmentKind::Grain:
        record.insert(QStringLiteral("grainSettings"), QJsonObject{{QStringLiteral("amount"), s.grain.amount},
                                                                   {QStringLiteral("size"), s.grain.size},
                                                                   {QStringLiteral("roughness"), s.grain.roughness},
                                                                   {QStringLiteral("seed"), double(s.grain.seed)}});
        break;
    case AdjustmentKind::BlackWhite: {
        const BlackWhiteSettings& w = s.blackWhite;
        record.insert(QStringLiteral("blackWhiteSettings"),
                      QJsonObject{{QStringLiteral("reds"), w.reds}, {QStringLiteral("yellows"), w.yellows}, {QStringLiteral("greens"), w.greens},
                                  {QStringLiteral("cyans"), w.cyans}, {QStringLiteral("blues"), w.blues}, {QStringLiteral("magentas"), w.magentas},
                                  {QStringLiteral("tint"), w.tint}, {QStringLiteral("tintHue"), w.tintHue},
                                  {QStringLiteral("tintSaturation"), w.tintSaturation}});
        break;
    }
    case AdjustmentKind::ColorBalance: {
        const ColorBalanceSettings& b = s.colorBalance;
        record.insert(QStringLiteral("colorBalanceSettings"),
                      QJsonObject{{QStringLiteral("shadowCyanRed"), b.shadows[0]}, {QStringLiteral("shadowMagentaGreen"), b.shadows[1]},
                                  {QStringLiteral("shadowYellowBlue"), b.shadows[2]}, {QStringLiteral("midCyanRed"), b.midtones[0]},
                                  {QStringLiteral("midMagentaGreen"), b.midtones[1]}, {QStringLiteral("midYellowBlue"), b.midtones[2]},
                                  {QStringLiteral("highlightCyanRed"), b.highlights[0]}, {QStringLiteral("highlightMagentaGreen"), b.highlights[1]},
                                  {QStringLiteral("highlightYellowBlue"), b.highlights[2]},
                                  {QStringLiteral("preserveLuminosity"), b.preserveLuminosity}});
        break;
    }
    case AdjustmentKind::Invert: break;
    case AdjustmentKind::GaussianBlur: record.insert(QStringLiteral("blurRadius"), s.filter.radius); break;
    case AdjustmentKind::MotionBlur:
        record.insert(QStringLiteral("motionAngle"), s.filter.angle);
        record.insert(QStringLiteral("motionDistance"), s.filter.distance);
        break;
    case AdjustmentKind::AddNoise:
        record.insert(QStringLiteral("noiseAmount"), s.filter.amount);
        record.insert(QStringLiteral("noiseGaussian"), s.filter.gaussian);
        record.insert(QStringLiteral("noiseMonochromatic"), s.filter.monochromatic);
        record.insert(QStringLiteral("noiseSeed"), double(s.filter.noiseSeed));
        break;
    case AdjustmentKind::Dither:
    case AdjustmentKind::Scanlines:
    case AdjustmentKind::LensCorrection:
    case AdjustmentKind::VolumetricLight:
    case AdjustmentKind::RimLight:
    case AdjustmentKind::CameraRaw:
    case AdjustmentKind::RemoveBackground:
    case AdjustmentKind::ContentAwareFill: break; // Filters only, never layers.
    case AdjustmentKind::Sharpen:
    case AdjustmentKind::ReduceNoise:
    case AdjustmentKind::ProgressiveBlur:
    case AdjustmentKind::RGBSplit:
    case AdjustmentKind::LensEffects:
    case AdjustmentKind::Vignette:
    case AdjustmentKind::BloomGlow:
    case AdjustmentKind::TonalContrast: {
        const FilterSettings& f = s.filter;
        // Every field the original requires of the object, the ones this port doesn't model kept as they were.
        QJsonObject o = record.value(QStringLiteral("filterLayerSettings")).toObject();
        const auto fill = [&o](const char* key, const QJsonValue& value) {
            if (!o.contains(QLatin1String(key))) o.insert(QLatin1String(key), value);
        };
        fill("progressiveFrom", 0);
        fill("progressiveTo", 20);
        fill("progressiveRadial", false);
        fill("progressiveInverted", false);
        fill("bloomAmount", 40);
        fill("bloomRadius", 24);
        fill("rgbSplitDistance", 10);
        fill("rgbSplitBlur", 0);
        fill("rgbSplitAngle", 0);
        fill("rgbSplitRadial", false);
        fill("rgbSplitReach", 1000);
        if (s.kind == AdjustmentKind::ProgressiveBlur || s.kind == AdjustmentKind::RGBSplit) {
            o.insert(QStringLiteral("progressiveFrom"), f.progressiveFrom);
            o.insert(QStringLiteral("progressiveTo"), f.progressiveTo);
            o.insert(QStringLiteral("progressiveRadial"), f.progressiveRadial);
            o.insert(QStringLiteral("progressiveInverted"), f.progressiveInverted);
            o.insert(QStringLiteral("rgbSplitDistance"), f.rgbSplitDistance);
            o.insert(QStringLiteral("rgbSplitBlur"), f.rgbSplitBlur);
            o.insert(QStringLiteral("rgbSplitAngle"), f.rgbSplitAngle);
            o.insert(QStringLiteral("rgbSplitRadial"), f.rgbSplitRadial);
            o.insert(QStringLiteral("rgbSplitReach"), f.rgbSplitReach);
            const std::pair<const char*, const std::optional<QPointF>*> points[] = {
                {"progressiveStart", &f.progressiveStart}, {"progressiveEnd", &f.progressiveEnd}, {"rgbSplitCenter", &f.rgbSplitCenter}};
            for (const auto& [key, point] : points) {
                if (*point) o.insert(QLatin1String(key), pointJson(*point));
                else o.remove(QLatin1String(key));
            }
        } else if (s.kind == AdjustmentKind::BloomGlow) {
            o.insert(QStringLiteral("bloomAmount"), f.bloomAmount);
            o.insert(QStringLiteral("bloomRadius"), f.bloomRadius);
        } else if (s.kind == AdjustmentKind::Vignette) {
            o.insert(QStringLiteral("vignette"),
                     QJsonObject{{QStringLiteral("amount"), f.vignetteAmount}, {QStringLiteral("color"), colorJson(f.vignetteColor)},
                                 {QStringLiteral("midpoint"), f.vignetteMidpoint}, {QStringLiteral("roundness"), f.vignetteRoundness},
                                 {QStringLiteral("feather"), f.vignetteFeather}, {QStringLiteral("highlights"), f.vignetteHighlights}});
        } else if (s.kind == AdjustmentKind::TonalContrast) {
            o.insert(QStringLiteral("tonal"),
                     QJsonObject{{QStringLiteral("amount"), f.tonalAmount}, {QStringLiteral("radius"), f.tonalRadius},
                                 {QStringLiteral("shadows"), f.tonalShadows}, {QStringLiteral("midtones"), f.tonalMidtones},
                                 {QStringLiteral("highlights"), f.tonalHighlights}});
        } else if (s.kind == AdjustmentKind::LensEffects) {
            const LensEffectSettings& l = f.lens;
            o.insert(QStringLiteral("lens"),
                     QJsonObject{{QStringLiteral("effect"), lensEffectName(l.effect)}, {QStringLiteral("threshold"), l.threshold},
                                 {QStringLiteral("flareAmount"), l.flareAmount}, {QStringLiteral("flareLength"), l.flareLength},
                                 {QStringLiteral("flareBlue"), l.flareBlue}, {QStringLiteral("starAmount"), l.starAmount},
                                 {QStringLiteral("starLength"), l.starLength}, {QStringLiteral("starPoints"), l.starPoints},
                                 {QStringLiteral("starAngle"), l.starAngle}, {QStringLiteral("mistStrength"), l.mistStrength},
                                 {QStringLiteral("mistSize"), l.mistSize}, {QStringLiteral("prismAmount"), l.prismAmount},
                                 {QStringLiteral("prismCopies"), l.prismCopies}, {QStringLiteral("prismOffset"), l.prismOffset},
                                 {QStringLiteral("prismAngle"), l.prismAngle}, {QStringLiteral("prismBothWays"), l.prismBothWays},
                                 {QStringLiteral("prismBlur"), l.prismBlur}, {QStringLiteral("prismFringe"), l.prismFringe},
                                 {QStringLiteral("bokehRadius"), l.bokehRadius}, {QStringLiteral("bokehBrightness"), l.bokehBrightness},
                                 {QStringLiteral("bokehRing"), l.bokehRing}, {QStringLiteral("bokehShape"), bokehShapeName(l.bokehShape)}});
        } else if (s.kind == AdjustmentKind::ReduceNoise) {
            o.insert(QStringLiteral("reduceNoise"),
                     QJsonObject{{QStringLiteral("strength"), f.reduceNoiseLuminance}, {QStringLiteral("details"), f.reduceNoiseDetail},
                                 {QStringLiteral("color"), f.reduceNoiseColor}});
        } else {
            o.insert(QStringLiteral("sharpen"),
                     QJsonObject{{QStringLiteral("amount"), f.sharpenAmount}, {QStringLiteral("radius"), f.sharpenRadius}});
        }
        record.insert(QStringLiteral("filterLayerSettings"), o);
        break;
    }
    }
    // The fields the original reads from every record, whatever its kind.
    if (!record.contains(QStringLiteral("hue"))) record.insert(QStringLiteral("hue"), 0);
    if (!record.contains(QStringLiteral("saturation"))) record.insert(QStringLiteral("saturation"), 0);
    if (!record.contains(QStringLiteral("lightness"))) record.insert(QStringLiteral("lightness"), 0);
    if (!record.contains(QStringLiteral("colorize"))) record.insert(QStringLiteral("colorize"), false);
    if (!record.contains(QStringLiteral("levels"))) record.insert(QStringLiteral("levels"), levelsJson(LevelsSettings()));
    if (!record.contains(QStringLiteral("curves"))) record.insert(QStringLiteral("curves"), curvesJson(CurvesSettings()));
    return record;
}

} // namespace pe::AdjustmentJson
