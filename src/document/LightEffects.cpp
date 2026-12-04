#include "document/LightEffects.h"
#include "document/LightMath.h"

#include <QObject>
#include <mutex>
#include <numbers>

namespace pe {

using namespace light;

namespace {

double clampTo(double value, double low, double high, double fallback) {
    return std::isfinite(value) ? std::min(high, std::max(low, value)) : fallback;
}

QColor clampedColor(const QColor& color, const QColor& fallback) { return color.isValid() ? color.toRgb() : fallback; }

float linearOf(double value) { return toLinear(float(std::clamp(value, 0.0, 1.0))); }

} // namespace

RimLight RimLightSettings::nextLight() const {
    RimLight light;
    light.angle = lights.empty() ? 135 : (lights.back().angle > 0 ? lights.back().angle - 180 : lights.back().angle + 180);
    // A cool one across from the first, then white.
    const QColor colors[] = {QColor::fromRgbF(0.7f, 0.84f, 1), QColor::fromRgbF(1, 1, 1)};
    light.color = colors[std::min<size_t>(std::max<size_t>(lights.size(), 1) - 1, 1)];
    light.width = lights.empty() ? 30 : lights.back().width;
    light.choke = lights.empty() ? 0 : lights.back().choke;
    return light;
}

bool RimLightSettings::isIdentity() const {
    return std::all_of(lights.begin(), lights.end(), [](const RimLight& l) { return l.strength == 0; });
}

RimLightSettings RimLightSettings::normalized() const {
    RimLightSettings r = *this;
    r.glow = clampTo(glow, 0, 100, 10);
    if (r.lights.size() > size_t(maximumLights)) r.lights.resize(size_t(maximumLights));
    for (RimLight& l : r.lights) {
        l.angle = clampTo(l.angle, -180, 180, 135);
        l.color = clampedColor(l.color, RimLight().color);
        l.strength = clampTo(l.strength, 0, 100, 50);
        l.width = clampTo(l.width, 0, 100, 30);
        l.choke = clampTo(l.choke, 0, 100, 0);
    }
    return r;
}

VolumetricLightSettings VolumetricLightSettings::normalized() const {
    VolumetricLightSettings r = *this;
    r.color = clampedColor(color, VolumetricLightSettings().color);
    r.intensity = clampTo(intensity, 0, 100, 30);
    r.length = clampTo(length, 0, 100, 0);
    r.haze = clampTo(haze, 0, 100, 60);
    r.size = clampTo(size, 0, 100, 20);
    r.shafts = clampTo(shafts, 0, 100, 0);
    r.distance = clampTo(distance, 0, 100, 30);
    r.depthContrast = clampTo(depthContrast, 0, 100, 0);
    if (center && !(std::isfinite(center->x()) && std::isfinite(center->y()))) r.center.reset();
    return r;
}

// MARK: Subject and depth

namespace {

std::mutex findersLock;
SubjectFinder::Finder subjectFinder, depthFinder;
SubjectFinder::Ready subjectReady, depthReady;

} // namespace

void SubjectFinder::setSubjectFinder(Finder finder, Ready ready) {
    std::lock_guard lock(findersLock);
    subjectFinder = std::move(finder);
    subjectReady = std::move(ready);
}

void SubjectFinder::setDepthFinder(Finder finder, Ready ready) {
    std::lock_guard lock(findersLock);
    depthFinder = std::move(finder);
    depthReady = std::move(ready);
}

bool SubjectFinder::hasSubjectModel() {
    std::lock_guard lock(findersLock);
    return subjectFinder && (!subjectReady || subjectReady());
}

bool SubjectFinder::hasDepthModel() {
    std::lock_guard lock(findersLock);
    return depthFinder && (!depthReady || depthReady());
}

QImage SubjectFinder::subject(const QImage& picture) {
    if (picture.isNull()) return {};
    Finder finder;
    {
        std::lock_guard lock(findersLock);
        finder = subjectFinder;
    }
    if (finder) {
        QImage found = finder(picture);
        if (!found.isNull()) return found.convertToFormat(QImage::Format_Grayscale8).scaled(picture.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }
    return fromTransparency(picture);
}

QImage SubjectFinder::fromTransparency(const QImage& picture) {
    // A cut-out layer: what's there is the subject. A layer with no transparency has none to tell.
    if (picture.isNull() || !picture.hasAlphaChannel()) return {};
    const QImage alpha = picture.convertToFormat(QImage::Format_Alpha8);
    bool clear = false, solid = false;
    for (int y = 0; y < alpha.height() && !(clear && solid); ++y) {
        const uchar* row = alpha.constScanLine(y);
        for (int x = 0; x < alpha.width(); ++x) {
            clear |= row[x] < 128;
            solid |= row[x] >= 128;
        }
    }
    if (!clear || !solid) return {};
    QImage mask(alpha.size(), QImage::Format_Grayscale8);
    for (int y = 0; y < alpha.height(); ++y) std::copy_n(alpha.constScanLine(y), alpha.width(), mask.scanLine(y));
    return mask;
}

QImage SubjectFinder::depth(const QImage& picture) {
    Finder finder;
    {
        std::lock_guard lock(findersLock);
        finder = depthFinder;
    }
    if (!finder || picture.isNull()) return {};
    QImage found = finder(picture);
    return found.isNull() ? found
                          : found.convertToFormat(QImage::Format_Grayscale8).scaled(picture.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
}

QString LightEffects::noSubjectMessage() {
    return QObject::tr("No subject found. Use a layer with its background removed, so the subject stands on transparency.");
}

// MARK: Shared

namespace {

// The picture in linear light, premultiplied, as Core Image works on it.
Buffer linearPremultiplied(const QImage& image) {
    Buffer b = Filters::toBuffer(image);
    rows(b.height, [&](int y) {
        float* p = b.at(0, y);
        for (int x = 0; x < b.width; ++x) {
            const float a = p[x * 4 + 3];
            for (int c = 0; c < 3; ++c) p[x * 4 + c] = a > 0 ? toLinear(std::clamp(p[x * 4 + c] / a, 0.0f, 1.0f)) * a : 0;
        }
    });
    return b;
}

QImage fromLinearPremultiplied(Buffer b, QImage::Format format) {
    rows(b.height, [&](int y) {
        float* p = b.at(0, y);
        for (int x = 0; x < b.width; ++x) {
            const float a = std::clamp(p[x * 4 + 3], 0.0f, 1.0f);
            for (int c = 0; c < 3; ++c) p[x * 4 + c] = a > 0 ? std::clamp(toGamma(std::max(0.0f, p[x * 4 + c] / a)), 0.0f, 1.0f) * a : 0;
        }
    });
    return Filters::fromBuffer(b, format);
}

Plane planeOf(const QImage& gray, int width, int height) {
    Plane p(width, height);
    if (gray.isNull()) return p;
    const QImage g = gray.size() == QSize(width, height) ? gray.convertToFormat(QImage::Format_Grayscale8)
                                                         : gray.convertToFormat(QImage::Format_Grayscale8).scaled(width, height, Qt::IgnoreAspectRatio,
                                                                                                                   Qt::SmoothTransformation);
    for (int y = 0; y < height; ++y) {
        const uchar* row = g.constScanLine(y);
        for (int x = 0; x < width; ++x) p.at(x, y) = row[x] / 255.0f;
    }
    return p;
}

Plane blurredPlane(Plane p, double sigma) {
    blurPlane(p, sigma);
    return p;
}

float readPlane(const Plane& p, int x, int y) { return p.at(std::clamp(x, 0, p.width - 1), std::clamp(y, 0, p.height - 1)); }

const float* readBuffer(const Buffer& b, int x, int y) { return b.at(std::clamp(x, 0, b.width - 1), std::clamp(y, 0, b.height - 1)); }

double smooth(double a, double b, double v) {
    const double t = std::clamp((v - a) / (b - a), 0.0, 1.0);
    return t * t * (3 - 2 * t);
}

// Which way is inwards in a blurred outline, y up; zero where it's flat.
std::array<double, 2> inwardsIn(const Plane& p, int x, int y) {
    const double dx = readPlane(p, x + 1, y) - readPlane(p, x - 1, y), dy = readPlane(p, x, y - 1) - readPlane(p, x, y + 1);
    const double length = std::hypot(dx, dy);
    return length > 1e-6 ? std::array<double, 2>{dx / length, dy / length} : std::array<double, 2>{0, 0};
}

// The inverse of the error function (Giles's approximation), for how far into a blurred edge a level lies.
double inverseError(double x) {
    double w = -std::log((1.0 - x) * (1.0 + x)), p;
    if (w < 5.0) {
        w -= 2.5;
        p = 2.81022636e-08; p = 3.43273939e-07 + p * w; p = -3.5233877e-06 + p * w; p = -4.39150654e-06 + p * w;
        p = 0.00021858087 + p * w; p = -0.00125372503 + p * w; p = -0.00417768164 + p * w; p = 0.246640727 + p * w;
        p = 1.50140941 + p * w;
    } else {
        w = std::sqrt(w) - 3.0;
        p = -0.000200214257; p = 0.000100950558 + p * w; p = 0.00134934322 + p * w; p = -0.00367342844 + p * w;
        p = 0.00573950773 + p * w; p = -0.0076224613 + p * w; p = 0.00943887047 + p * w; p = 1.00167406 + p * w;
        p = 2.83297682 + p * w;
    }
    return p * x;
}

} // namespace

// MARK: Rim Light

// Worked out the way games light flat sprites: the subject's outline is rounded into a surface that faces sideways at
// the edge and turns to face the camera a light's Width in, the photo's fine detail pressed into it as bumps, and each
// light, from a little behind the subject, brightens what faces it. Past the edge, loose strands that stand out from
// the backdrop catch it too.
QImage LightEffects::rimLight(const QImage& image, const QImage& subjectMask, const RimLightSettings& raw) {
    const RimLightSettings settings = raw.normalized();
    if (image.isNull() || subjectMask.isNull() || settings.isIdentity()) return image;
    const Buffer picture = linearPremultiplied(image);
    const int w = picture.width, h = picture.height;
    const double side = std::max(w, h);
    const Plane coverage = planeOf(subjectMask, w, h);
    // The outline the form is rounded from: the mask's grays pushed apart, so its edge is where the subject's is.
    Plane outline = coverage;
    for (float& v : outline.values) v = std::clamp(v * 1.6f - 0.3f, 0.0f, 1.0f);
    // The photo's gray as it's seen, for its detail.
    const Buffer seen = Filters::toBuffer(image);
    Plane gray(w, h);
    rows(h, [&](int y) {
        for (int x = 0; x < w; ++x) {
            const float* p = seen.at(x, y);
            const float a = p[3];
            gray.at(x, y) = a > 0 ? (0.2126f * p[0] + 0.7152f * p[1] + 0.0722f * p[2]) / a : 0;
        }
    });
    const Plane fine = blurredPlane(gray, 1), coarse = blurredPlane(gray, std::max(2.0, side / 400));
    // The backdrop behind the subject, from around it: the photo outside the outline spread in under it. How far a
    // pixel differs from it picks out loose strands; how much it varies says how far a strand must stand out.
    Plane open = outline;
    for (float& v : open.values) v = 1 - v;
    const double spread = side * 0.01;
    const Plane openBlurred = blurredPlane(open, spread);
    Buffer weighted = picture, squares = picture;
    rows(h, [&](int y) {
        for (int x = 0; x < w; ++x) {
            float* a = weighted.at(x, y);
            float* s = squares.at(x, y);
            for (int c = 0; c < 4; ++c) {
                s[c] = s[c] * s[c] * open.at(x, y);
                a[c] *= open.at(x, y);
            }
        }
    });
    weighted = blurred(std::move(weighted), spread);
    squares = blurred(std::move(squares), spread);
    Buffer backdrop = blank(w, h), busy = blank(w, h);
    rows(h, [&](int y) {
        for (int x = 0; x < w; ++x) {
            const float under = openBlurred.at(x, y) + 0.001f;
            for (int c = 0; c < 3; ++c) {
                const float behind = weighted.at(x, y)[c] / under;
                backdrop.at(x, y)[c] = std::abs(picture.at(x, y)[c] - behind);
                busy.at(x, y)[c] = std::abs(squares.at(x, y)[c] / under - behind * behind);
            }
        }
    });
    const Plane near = blurredPlane(outline, side * 0.015);
    Buffer light = blank(w, h);
    for (const RimLight& rim : settings.lights) {
        if (rim.strength <= 0) continue;
        const double width = side * (0.002 + rim.width / 100 * 0.03);
        const double reach = std::max(1.0, width / 1.5);
        const Plane edge = blurredPlane(outline, reach);
        const double detailScale = side / 250, choke = rim.choke / 100;
        const double angle = rim.angle * std::numbers::pi / 180;
        // From a little behind the subject, so it reaches only what turns away from the camera.
        double dir[3] = {std::cos(angle), std::sin(angle), -0.2};
        const double norm = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
        for (double& d : dir) d /= norm;
        const double strength = rim.strength / 100 * 10;
        const double color[3] = {linearOf(rim.color.redF()) * strength, linearOf(rim.color.greenF()) * strength,
                                 linearOf(rim.color.blueF()) * strength};
        const auto facing = [&](double nx, double ny) {
            const double length = std::sqrt(nx * nx + ny * ny + 1);
            return std::pow(std::max(0.0, (nx * dir[0] + ny * dir[1] + dir[2]) / length), 1.6);
        };
        rows(h, [&](int y) {
            for (int x = 0; x < w; ++x) {
                const float covered = coverage.at(x, y), closeness = near.at(x, y);
                if (covered <= 0.002f && closeness <= 0.002f) continue;
                const float* c = picture.at(x, y);
                const float alpha = c[3];
                double tint[3];
                for (int i = 0; i < 3; ++i) tint[i] = color[i] * ((alpha > 0 ? std::max(0.0f, c[i] / alpha) : 0.0f) * 0.7 + 0.45);
                // How far in from the edge: a hard edge blurred by `reach` is at half where the edge is.
                const double level = std::clamp(double(edge.at(x, y)), 0.001, 0.999);
                const double depth = reach * std::sqrt(2.0) * inverseError(2.0 * level - 1.0);
                const auto inwards = inwardsIn(edge, x, y);
                const auto detail = [&](int dx, int dy) { return readPlane(fine, x + dx, y + dy) - readPlane(coarse, x + dx, y + dy); };
                const double bumpX = (detail(1, 0) - detail(-1, 0)) / 2, bumpY = (detail(0, -1) - detail(0, 1)) / 2;
                const double lit = facing(-inwards[0] * 2.75 - bumpX * detailScale, -inwards[1] * 2.75 - bumpY * detailScale);
                const double t = std::max(depth, 0.0) / width;
                const double held = 1 - smooth(std::max(0.0, (choke - 0.3) / 0.7) * 0.95, 1, t);
                const double tail = std::exp(-2.2 * t);
                const double reaches = (choke < 0.3 ? tail + (held - tail) * (choke / 0.3) : held) * (1 - smooth(1.5, 1.9, t));
                const double catches = std::clamp(1.0 + detail(0, 0) * 6.0, 0.3, 1.8);
                const double inside = smooth(-1.5, 1.5, depth);
                double added[3];
                for (int i = 0; i < 3; ++i) added[i] = tint[i] * lit * reaches * catches * covered * inside;
                // Past the edge, loose strands: whatever near the subject stands out from the backdrop by more than the
                // backdrop varies on its own.
                const float* apart = backdrop.at(x, y);
                const float* varies = busy.at(x, y);
                const double differs = std::max({apart[0], apart[1], apart[2]});
                const double spreadHere = std::sqrt(std::max(0.0f, std::max({varies[0], varies[1], varies[2]})));
                const double strand = std::clamp((differs - 0.03 - 2.5 * spreadHere) / 0.1, 0.0, 1.0) * smooth(0, 0.1, closeness) * (1 - inside);
                if (strand > 0) {
                    const auto away = inwardsIn(near, x, y);
                    const double faces = facing(-away[0] * 2.75, -away[1] * 2.75);
                    for (int i = 0; i < 3; ++i) added[i] += tint[i] * faces * strand;
                }
                float* o = light.at(x, y);
                for (int i = 0; i < 3; ++i) o[i] += float(added[i] * alpha);
            }
        });
    }
    if (settings.glow > 0) {
        // The rims' light in the air behind the subject, a halo and a wider haze, wrapping a little way in across the
        // subject's edge.
        const double amount = settings.glow / 100 * 4;
        Buffer halo = blurred(light, side * 0.012), haze = blurred(light, side * 0.035);
        const Plane around = blurredPlane(outline, side * 0.008);
        rows(h, [&](int y) {
            for (int x = 0; x < w; ++x) {
                const float mask = std::clamp(2 - 2 * around.at(x, y), 0.0f, 1.0f);
                for (int c = 0; c < 3; ++c)
                    light.at(x, y)[c] += float((halo.at(x, y)[c] * amount * 0.6 + haze.at(x, y)[c] * amount) * mask);
            }
        });
    }
    // Laid over the photo the way light builds up on a lit surface: eased toward 1, then screened over.
    Buffer result = picture;
    rows(h, [&](int y) {
        for (int x = 0; x < w; ++x) {
            float* o = result.at(x, y);
            const float a = o[3];
            if (a <= 0) continue;
            for (int c = 0; c < 3; ++c) {
                const float base = std::clamp(o[c] / a, 0.0f, 1.0f);
                const float eased = 1 - std::exp(-std::max(0.0f, light.at(x, y)[c]));
                o[c] = (1 - (1 - base) * (1 - eased)) * a;
            }
        }
    });
    return fromLinearPremultiplied(std::move(result), image.format());
}

// MARK: Volumetric Light

namespace {

double hashOf(double n) {
    const double v = std::sin(n * 12.9898) * 43758.5453;
    return v - std::floor(v);
}

// Smooth noise around the light, one value per `cells` around the circle.
double around(double angle, double cells, double seed) {
    const double u = (angle / (2 * std::numbers::pi) + 0.5) * cells;
    const double i = std::floor(u);
    double f = u - i;
    f = f * f * (3 - 2 * f);
    const double a = hashOf(std::fmod(i, cells) + seed), b = hashOf(std::fmod(i + 1, cells) + seed);
    return a + (b - a) * f;
}

struct VolumeParameters {
    double tint[3]{}, color[3]{};
    double side = 1, size = 1, length = 0, shafts = 0, haze = 0;
};

VolumeParameters volumeParameters(const VolumetricLightSettings& s, double side) {
    VolumeParameters p;
    const double tint[3] = {linearOf(s.color.redF()), linearOf(s.color.greenF()), linearOf(s.color.blueF())};
    for (int c = 0; c < 3; ++c) {
        p.tint[c] = tint[c];
        p.color[c] = tint[c] * s.intensity / 100 * 5;
    }
    p.side = side;
    p.size = std::max(1.0, side * (0.02 + s.size / 100 * 0.4));
    p.length = s.length / 100;
    p.shafts = s.shafts / 100;
    p.haze = s.haze / 100;
    return p;
}

// The beams, gathered at each pixel of `picture` along the line back toward the light: what gives off light is the
// light itself where the photo lets it through and the photo's bright openings near it, the subject blocking both.
Plane beams(const Buffer& picture, const Plane& subject, double peak, QPointF lightAt, const VolumeParameters& p) {
    const int w = picture.width, h = picture.height;
    const auto emission = [&](double x, double y) {
        float color[3];
        sample(picture, std::clamp(x, 0.5, w - 0.5), std::clamp(y, 0.5, h - 0.5), color);
        const double bright = std::clamp((0.2126 * color[0] + 0.7152 * color[1] + 0.0722 * color[2]) / peak, 0.0, 1.0);
        const int sx = std::clamp(int(x), 0, w - 1), sy = std::clamp(int(y), 0, h - 1);
        const double blocked = subject.at(sx, sy);
        const double ax = x - lightAt.x(), ay = y - lightAt.y();
        const double distance = std::hypot(ax, ay);
        const double open = std::clamp((bright - 0.08) / 0.3, 0.0, 1.0);
        const double disc = std::exp(-2.0 * (distance / p.size) * (distance / p.size));
        const double openings = std::clamp((bright - 0.45) / 0.45, 0.0, 1.0) * std::exp(-distance / (p.side * 0.5));
        // y up, as the original measures its angles.
        const double angle = std::atan2(-ay, ax);
        const double wave = 0.6 * around(angle, 97, 3.1) + 0.4 * around(angle, 251, 7.7);
        const double broken = 1 - p.shafts + p.shafts * wave * wave * 1.8;
        return (disc * (0.25 + 0.75 * open) + openings) * (1 - blocked) * broken;
    };
    Plane out(w, h);
    rows(h, [&](int y) {
        for (int x = 0; x < w; ++x) {
            const double hx = x + 0.5, hy = y + 0.5;
            constexpr int samples = 96;
            const double stepX = (lightAt.x() - hx) * p.length / samples, stepY = (lightAt.y() - hy) * p.length / samples;
            const double jitter = hashOf(x * 0.618 + y * 1.414);
            double sum = 0, weight = 1;
            if (p.length <= 0) {
                // Every sample in one place.
                const double e = emission(hx, hy);
                for (int i = 0; i < samples; ++i, weight *= 0.985) sum += e * weight;
            } else {
                for (int i = 0; i < samples; ++i, weight *= 0.985) sum += emission(hx + stepX * (i + jitter), hy + stepY * (i + jitter)) * weight;
            }
            out.at(x, y) = float(sum / samples * 4);
        }
    });
    return out;
}

// The depth the haze goes by: spread out by Depth Contrast, softened, and the subject held near when it's kept clear.
Plane shapedDepth(const QImage& depthMap, const Plane& subject, int w, int h, double side, const VolumetricLightSettings& settings) {
    Plane d = planeOf(depthMap, w, h);
    if (settings.depthContrast > 0 && d.values.size() > 1) {
        std::vector<size_t> order(d.values.size());
        for (size_t i = 0; i < order.size(); ++i) order[i] = i;
        std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return d.values[a] < d.values[b]; });
        const float last = float(order.size() - 1), amount = float(settings.depthContrast / 100);
        std::vector<float> spread = d.values;
        for (size_t rank = 0; rank < order.size(); ++rank) spread[order[rank]] += (rank / last - d.values[order[rank]]) * amount;
        d.values = std::move(spread);
    }
    blurPlane(d, side * 0.0015);
    if (settings.keepsSubjectClear && subject.values.size() == d.values.size())
        for (size_t i = 0; i < d.values.size(); ++i) d.values[i] += (std::max(d.values[i], 0.9f) - d.values[i]) * subject.values[i];
    return d;
}

} // namespace

QImage LightEffects::volumetricLight(const QImage& image, const QImage& subjectMask, const QImage& depthMap,
                                     const VolumetricLightSettings& raw, QPointF lightAt) {
    const VolumetricLightSettings settings = raw.normalized();
    if (image.isNull() || settings.isIdentity()) return image;
    const Buffer picture = linearPremultiplied(image);
    const int w = picture.width, h = picture.height;
    const double side = std::max(w, h);
    const Plane subject = planeOf(subjectMask, w, h);
    // The photo's own lights, each glowing into the haze in its own color: what's brighter than half white and than
    // half again the light around it.
    Buffer cutoff = blurred(picture, side * 0.04);
    Buffer lights = picture;
    for (size_t i = 0; i < lights.pixels.size(); ++i) {
        if (i % 4 == 3) continue;
        lights.pixels[i] = std::max(0.0f, lights.pixels[i] - std::max(0.5f, cutoff.pixels[i] * 1.5f));
    }
    Buffer glows = blurred(lights, side * 0.012);
    {
        const Buffer wide = blurred(lights, side * 0.05);
        for (size_t i = 0; i < glows.pixels.size(); ++i) glows.pixels[i] += 2 * wide.pixels[i];
    }
    // The air lit by the scene itself.
    const Buffer ambient = blurred(picture, side * 0.12);
    const Plane near = blurredPlane(subject, std::max(1.0, side * 0.003));
    // The beams, soft, so worked out at half size.
    const int hw = std::max(1, w / 2), hh = std::max(1, h / 2);
    const Buffer small = resized(picture, hw, hh);
    Plane smallSubject(hw, hh);
    for (int y = 0; y < hh; ++y)
        for (int x = 0; x < hw; ++x) smallSubject.at(x, y) = subject.at(std::min(w - 1, x * 2), std::min(h - 1, y * 2));
    double peak = 0;
    {
        const Buffer soft = blurred(picture, 2);
        for (size_t i = 1; i < soft.pixels.size(); i += 4) peak = std::max(peak, double(soft.pixels[i]));
    }
    const VolumeParameters halfParameters = volumeParameters(settings, side / 2);
    Plane gathered = beams(small, smallSubject, std::max(0.05, peak), lightAt * 0.5, halfParameters);
    blurPlane(gathered, 1);
    // How far away each part is: from the depth when there is one, otherwise guessed.
    std::optional<Plane> depth;
    std::vector<float> distances;
    if (!depthMap.isNull()) {
        Plane d = shapedDepth(depthMap, subject, w, h, side, settings);
        distances.reserve(d.values.size());
        for (float v : d.values) distances.push_back(1 - v);
        std::sort(distances.begin(), distances.end());
        depth = std::move(d);
    }
    const float share = float(settings.distance / 100);
    float start = share * 0.6f, end = share * 0.6f + 0.5f;
    if (!distances.empty()) {
        const auto at = [&](float s) { return distances[std::min(distances.size() - 1, size_t(std::max(0.0f, s) * float(distances.size() - 1)))]; };
        start = std::min(at(share), 0.9f);
        end = std::max(at(std::min(1.0f, share + 0.45f)), start + 0.45f);
    }
    end = std::max(end, start + 0.01f);
    const VolumeParameters p = volumeParameters(settings, side);
    Buffer result = picture;
    rows(h, [&](int y) {
        for (int x = 0; x < w; ++x) {
            float* o = result.at(x, y);
            const float a = o[3];
            if (a <= 0) continue;
            const double sx = std::clamp((x + 0.5) / 2, 0.5, hw - 0.5), sy = std::clamp((y + 0.5) / 2, 0.5, hh - 0.5);
            // The beams enlarged back, bilinearly.
            const double fx = sx - 0.5, fy = sy - 0.5;
            const int x0 = int(fx), y0 = int(fy), x1 = std::min(hw - 1, x0 + 1), y1 = std::min(hh - 1, y0 + 1);
            const double tx = fx - x0, ty = fy - y0;
            const double beam = (gathered.at(x0, y0) * (1 - tx) + gathered.at(x1, y0) * tx) * (1 - ty)
                                + (gathered.at(x0, y1) * (1 - tx) + gathered.at(x1, y1) * tx) * ty;
            const double front = std::clamp(double(near.at(x, y)), 0.0, 1.0);
            double far;
            if (depth) {
                far = 1 - std::clamp(double(depth->at(x, y)), 0.0, 1.0);
            } else {
                // The foot of the frame is the ground near the camera, higher up is further off; the subject is nearer.
                const double down = (y + 0.5) / std::max(1, h);
                far = (1 - smooth(0.45, 1.05, down)) * (1 - 0.8 * front);
            }
            const double glow = std::exp(-std::hypot(x + 0.5 - lightAt.x(), y + 0.5 - lightAt.y()) / (p.side * 0.35));
            const double ramp = smooth(start, end, far);
            const double fog = 1 - std::exp(-3 * p.haze * (0.12 + 0.88 * ramp));
            for (int c = 0; c < 3; ++c) {
                const double air = std::max(0.0f, ambient.at(x, y)[c]);
                const double fogColor = air * (1 + (p.tint[c] - 1) * 0.6) * 0.9 + p.tint[c] * glow * 0.45;
                const double base = std::max(0.0f, o[c] / a);
                const double veiled = base + (fogColor - base) * fog + std::max(0.0f, glows.at(x, y)[c]) * p.haze * 1.6 * (0.3 + 0.7 * ramp);
                const double added = p.color[c] * beam * 0.5 * (1 - 0.92 * front);
                double lit = 1 - (1 - std::min(veiled, 1.0)) * std::exp(-added);
                lit = std::max(lit, veiled + (lit - std::min(veiled, 1.0)));
                o[c] = float(lit * a);
            }
        }
    });
    return fromLinearPremultiplied(std::move(result), image.format());
}

QImage LightEffects::depthMap(const QImage& depth, const QImage& subjectMask, const VolumetricLightSettings& raw) {
    if (depth.isNull()) return {};
    const VolumetricLightSettings settings = raw.normalized();
    const int w = depth.width(), h = depth.height();
    const Plane subject = subjectMask.isNull() ? Plane(w, h) : planeOf(subjectMask, w, h);
    const Plane d = shapedDepth(depth, subject, w, h, std::max(w, h), settings);
    QImage map(w, h, QImage::Format_RGB32);
    for (int y = 0; y < h; ++y) {
        auto* row = reinterpret_cast<QRgb*>(map.scanLine(y));
        for (int x = 0; x < w; ++x) {
            const int v = int(std::lround(std::clamp(d.values[size_t(y) * w + x], 0.0f, 1.0f) * 255));
            row[x] = qRgb(v, v, v);
        }
    }
    return map;
}

QPointF LightEffects::brightestPoint(const QImage& image) {
    const QPointF middle(image.width() / 2.0, image.height() / 2.0);
    if (image.isNull()) return middle;
    const int side = 64;
    const int width = std::max(1, image.width() >= image.height() ? side : side * image.width() / std::max(1, image.height()));
    const int height = std::max(1, image.height() >= image.width() ? side : side * image.height() / std::max(1, image.width()));
    const QImage small = image.convertToFormat(QImage::Format_RGBA8888_Premultiplied).scaled(width, height, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    std::vector<double> gray(size_t(width) * size_t(height));
    for (int y = 0; y < height; ++y) {
        const uchar* p = small.constScanLine(y);
        for (int x = 0; x < width; ++x) gray[size_t(y * width + x)] = 0.2126 * p[x * 4] + 0.7152 * p[x * 4 + 1] + 0.0722 * p[x * 4 + 2];
    }
    // Lightly smoothed, so a speck doesn't count as an area.
    std::vector<double> bright(gray.size());
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            double sum = 0, count = 0;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    const int sx = x + dx, sy = y + dy;
                    if (sx < 0 || sy < 0 || sx >= width || sy >= height) continue;
                    sum += gray[size_t(sy * width + sx)];
                    ++count;
                }
            bright[size_t(y * width + x)] = sum / count;
        }
    const double peak = *std::max_element(bright.begin(), bright.end());
    if (!(peak > 0)) return middle;
    // The connected areas near the top brightness, each weighed by its size and brightness.
    const double threshold = peak * 0.75;
    std::vector<int> area(bright.size(), -1);
    double bestScore = -1;
    size_t bestAt = 0;
    for (size_t start = 0; start < bright.size(); ++start) {
        if (bright[start] < threshold || area[start] >= 0) continue;
        std::vector<size_t> stack{start};
        double score = 0;
        size_t brightest = start;
        area[start] = int(start);
        while (!stack.empty()) {
            const size_t index = stack.back();
            stack.pop_back();
            score += bright[index];
            if (bright[index] > bright[brightest]) brightest = index;
            const int x = int(index % size_t(width)), y = int(index / size_t(width));
            const std::pair<int, int> next[] = {{x - 1, y}, {x + 1, y}, {x, y - 1}, {x, y + 1}};
            for (const auto& [nx, ny] : next) {
                if (nx < 0 || ny < 0 || nx >= width || ny >= height) continue;
                const size_t n = size_t(ny * width + nx);
                if (area[n] < 0 && bright[n] >= threshold) {
                    area[n] = int(start);
                    stack.push_back(n);
                }
            }
        }
        if (score > bestScore) {
            bestScore = score;
            bestAt = brightest;
        }
    }
    return QPointF((double(bestAt % size_t(width)) + 0.5) * image.width() / width, (double(bestAt / size_t(width)) + 0.5) * image.height() / height);
}

} // namespace pe
