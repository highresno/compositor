#include "document/RawDevelop.h"

#include "document/Document.h"
#include "document/ImageImport.h"

#include <QFile>
#include <QMutex>
#include <QMutexLocker>

#include <algorithm>
#include <cmath>

#ifdef PE_HAS_LIBRAW
#include <libraw/libraw.h>
#endif

namespace pe::RawDevelop {

namespace {

// MARK: Color temperature

// The Planckian locus in CIE 1931 xy (Kim et al.'s cubic fit, 1667–25000 K).
void planckian(double kelvin, double& x, double& y) {
    const double t = std::clamp(kelvin, 1667.0, 25000.0), t2 = t * t, t3 = t2 * t;
    x = t <= 4000 ? -0.2661239e9 / t3 - 0.2343589e6 / t2 + 0.8776956e3 / t + 0.179910
                  : -3.0258469e9 / t3 + 2.1070379e6 / t2 + 0.2226347e3 / t + 0.240390;
    const double x2 = x * x, x3 = x2 * x;
    y = t <= 2222   ? -1.1063814 * x3 - 1.34811020 * x2 + 2.18555832 * x - 0.20219683
        : t <= 4000 ? -0.9549476 * x3 - 1.37418593 * x2 + 2.09137015 * x - 0.16748867
                    : 3.0817580 * x3 - 5.87338670 * x2 + 3.75112997 * x - 0.37001483;
}

void toUv(double x, double y, double& u, double& v) {
    const double d = -2 * x + 12 * y + 3;
    u = 4 * x / d;
    v = 6 * y / d;
}

void fromUv(double u, double v, double& x, double& y) {
    const double d = 2 * u - 8 * v + 4;
    x = 3 * u / d;
    y = 2 * v / d;
}

// The locus at `kelvin` in uv, and the unit normal pointing above it (toward green).
void locus(double kelvin, double& u, double& v, double& nu, double& nv) {
    double x, y, x2, y2, u2, v2;
    planckian(kelvin, x, y);
    planckian(kelvin + 1, x2, y2);
    toUv(x, y, u, v);
    toUv(x2, y2, u2, v2);
    const double du = u2 - u, dv = v2 - v, length = std::hypot(du, dv);
    // Along rising temperature the locus runs left; its left-hand normal points up, toward green.
    nu = length > 0 ? -dv / length : 0;
    nv = length > 0 ? du / length : 1;
    if (nv < 0) nu = -nu, nv = -nv;
}

// Tint's scale: 150 is about the distance Lightroom's full tint moves the white off the locus.
constexpr double tintPerDuv = 3000;

void xyzToLinearSrgb(const double xyz[3], double rgb[3]) {
    rgb[0] = 3.2404542 * xyz[0] - 1.5371385 * xyz[1] - 0.4985314 * xyz[2];
    rgb[1] = -0.9692660 * xyz[0] + 1.8760108 * xyz[1] + 0.0415560 * xyz[2];
    rgb[2] = 0.0556434 * xyz[0] - 0.2040259 * xyz[1] + 1.0572252 * xyz[2];
}

void linearSrgbToXyz(const double rgb[3], double xyz[3]) {
    xyz[0] = 0.4124564 * rgb[0] + 0.3575761 * rgb[1] + 0.1804375 * rgb[2];
    xyz[1] = 0.2126729 * rgb[0] + 0.7151522 * rgb[1] + 0.0721750 * rgb[2];
    xyz[2] = 0.0193339 * rgb[0] + 0.1191920 * rgb[1] + 0.9503041 * rgb[2];
}

double toLinear(double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); }
double toSrgb(double v) { return v <= 0.0031308 ? 12.92 * v : 1.055 * std::pow(v, 1 / 2.4) - 0.055; }

// Boost below 1 flattens the camera-like curve: less contrast about the middle, a little less color.
void applyBoost(double rgb[3], double boost) {
    const double flat = 1 - std::clamp(boost, 0.0, 1.0);
    if (flat <= 0) return;
    const double gray = 0.2126 * rgb[0] + 0.7152 * rgb[1] + 0.0722 * rgb[2];
    for (int c = 0; c < 3; ++c) {
        double v = gray + (rgb[c] - gray) * (1 - 0.15 * flat);
        v = 0.5 + (v - 0.5) * (1 - 0.25 * flat);
        rgb[c] = v;
    }
}

// MARK: LibRaw

#ifdef PE_HAS_LIBRAW

bool invert3(const double m[3][3], double out[3][3]) {
    const double det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                       m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
    if (std::abs(det) < 1e-12) return false;
    out[0][0] = (m[1][1] * m[2][2] - m[1][2] * m[2][1]) / det;
    out[0][1] = (m[0][2] * m[2][1] - m[0][1] * m[2][2]) / det;
    out[0][2] = (m[0][1] * m[1][2] - m[0][2] * m[1][1]) / det;
    out[1][0] = (m[1][2] * m[2][0] - m[1][0] * m[2][2]) / det;
    out[1][1] = (m[0][0] * m[2][2] - m[0][2] * m[2][0]) / det;
    out[1][2] = (m[0][2] * m[1][0] - m[0][0] * m[1][2]) / det;
    out[2][0] = (m[1][0] * m[2][1] - m[1][1] * m[2][0]) / det;
    out[2][1] = (m[0][1] * m[2][0] - m[0][0] * m[2][1]) / det;
    out[2][2] = (m[0][0] * m[1][1] - m[0][1] * m[1][0]) / det;
    return true;
}

// The camera's view of the white of each light: its color matrix (camera to sRGB, once balanced for daylight) and its
// daylight multipliers.
struct Camera {
    double rgbCam[3][3];
    double camRgb[3][3];
    double daylight[3];
    double asShot[3]; // The camera's own multipliers.
    bool valid = false;
};

Camera cameraOf(const libraw_data_t* raw) {
    Camera camera;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) camera.rgbCam[i][j] = raw->color.rgb_cam[i][j];
        camera.daylight[i] = raw->color.pre_mul[i] > 0 ? raw->color.pre_mul[i] : 1;
        camera.asShot[i] = raw->color.cam_mul[i] > 0 ? raw->color.cam_mul[i] : camera.daylight[i];
    }
    camera.valid = invert3(camera.rgbCam, camera.camRgb);
    return camera;
}

// One file stays open, unpacked, so the preview can develop it again for each choice. Developing writes the
// multipliers it used over the camera's own, so those are kept as the file opened.
struct OpenRaw {
    QMutex lock;
    QString path;
    libraw_data_t* raw = nullptr;
    Camera camera;
    ~OpenRaw() {
        if (raw) libraw_close(raw);
    }
};

OpenRaw& openRaw() {
    static OpenRaw open;
    return open;
}

// Called with the lock held: the file at `path`, unpacked.
libraw_data_t* rawFor(OpenRaw& open, const QString& path) {
    if (open.raw && open.path == path) return open.raw;
    if (open.raw) libraw_close(open.raw);
    open.raw = libraw_init(0);
    open.path = path;
    if (!open.raw) return nullptr;
    if (libraw_open_file(open.raw, QFile::encodeName(path).constData()) != LIBRAW_SUCCESS || libraw_unpack(open.raw) != LIBRAW_SUCCESS) {
        libraw_close(open.raw);
        open.raw = nullptr;
        open.path.clear();
        return nullptr;
    }
    open.camera = cameraOf(open.raw);
    return open.raw;
}

// Linear sRGB of the light the camera's multipliers balance for.
void lightOfMultipliers(const Camera& camera, const double multipliers[3], double rgb[3]) {
    double balanced[3];
    for (int i = 0; i < 3; ++i) balanced[i] = camera.daylight[i] / multipliers[i];
    for (int i = 0; i < 3; ++i) rgb[i] = camera.rgbCam[i][0] * balanced[0] + camera.rgbCam[i][1] * balanced[1] + camera.rgbCam[i][2] * balanced[2];
}

// The camera multipliers that make the white of `kelvin` and `tint` neutral, green 1.
void multipliersFor(const Camera& camera, double kelvin, double tint, float out[4]) {
    double white[3];
    whiteOf(kelvin, tint, white);
    double raw[3];
    for (int i = 0; i < 3; ++i)
        raw[i] = (camera.camRgb[i][0] * white[0] + camera.camRgb[i][1] * white[1] + camera.camRgb[i][2] * white[2]) / camera.daylight[i];
    const double green = raw[1] > 0 ? raw[1] : 1;
    for (int i = 0; i < 3; ++i) out[i] = float(raw[i] > 1e-6 ? green / raw[i] : 1);
    out[3] = out[1];
}
#endif

QImage fromMemImage(const void* data, int width, int height) {
    QImage image(width, height, QImage::Format_RGBA64_Premultiplied);
    if (image.isNull()) return {};
    const auto* in = static_cast<const quint16*>(data);
    for (int y = 0; y < height; ++y) {
        auto* out = reinterpret_cast<quint16*>(image.scanLine(y));
        for (int x = 0; x < width; ++x) {
            const quint16* pixel = in + (qsizetype(y) * width + x) * 3;
            out[x * 4] = pixel[0], out[x * 4 + 1] = pixel[1], out[x * 4 + 2] = pixel[2], out[x * 4 + 3] = 0xffff;
        }
    }
    return image;
}

// Exposure past what LibRaw takes, and Boost, on developed pixels.
QImage finished(QImage image, double gain, double boost) {
    if ((std::abs(gain - 1) < 1e-9 && boost >= 1) || image.isNull()) return image;
    for (int y = 0; y < image.height(); ++y) {
        auto* row = reinterpret_cast<quint16*>(image.scanLine(y));
        for (int x = 0; x < image.width() * 4; x += 4) {
            double rgb[3];
            for (int c = 0; c < 3; ++c) rgb[c] = toSrgb(toLinear(row[x + c] / 65535.0) * gain);
            applyBoost(rgb, boost);
            for (int c = 0; c < 3; ++c) row[x + c] = quint16(std::lround(std::clamp(rgb[c], 0.0, 1.0) * 65535));
        }
    }
    return image;
}

QImage limited(const QImage& image, int limit) {
    if (limit <= 0 || image.isNull() || std::max(image.width(), image.height()) <= limit) return image;
    return image.scaled(limit, limit, Qt::KeepAspectRatio, Qt::SmoothTransformation);
}

} // namespace

bool Settings::isAsShot() const {
    return exposure == 0 && temperature == asShotTemperature && tint == asShotTint && boost == 1 && noiseReduction == 0 &&
           !lensCorrection && !highlightRecovery;
}

void Settings::reset() {
    exposure = 0;
    temperature = asShotTemperature;
    tint = asShotTint;
    boost = 1;
    noiseReduction = 0;
    lensCorrection = false;
    highlightRecovery = false;
}

Settings Settings::clamped() const {
    Settings s = *this;
    const auto fix = [](double v, double lo, double hi, double fallback) { return std::isfinite(v) ? std::clamp(v, lo, hi) : fallback; };
    s.exposure = fix(exposure, exposureMin, exposureMax, 0);
    s.temperature = fix(temperature, temperatureMin, temperatureMax, asShotTemperature);
    s.tint = fix(tint, tintMin, tintMax, 0);
    s.boost = fix(boost, 0, 1, 1);
    s.noiseReduction = supportsNoiseReduction ? fix(noiseReduction, 0, 1, 0) : 0;
    s.lensCorrection = lensCorrection && supportsLensCorrection;
    s.highlightRecovery = highlightRecovery && supportsHighlightRecovery;
    return s;
}

void whiteOf(double kelvin, double tint, double rgb[3]) {
    double u, v, nu, nv, x, y;
    locus(std::clamp(kelvin, 1667.0, 25000.0), u, v, nu, nv);
    const double duv = -tint / tintPerDuv; // Magenta is below the locus.
    fromUv(u + nu * duv, v + nv * duv, x, y);
    const double xyz[3] = {x / y, 1, (1 - x - y) / y};
    xyzToLinearSrgb(xyz, rgb);
    const double green = rgb[1] > 0 ? rgb[1] : 1;
    for (int c = 0; c < 3; ++c) rgb[c] /= green;
}

void temperatureOf(const double rgb[3], double& kelvin, double& tint) {
    double xyz[3];
    linearSrgbToXyz(rgb, xyz);
    const double sum = xyz[0] + xyz[1] + xyz[2];
    if (!(sum > 0)) {
        kelvin = 6500, tint = 0;
        return;
    }
    double u, v;
    toUv(xyz[0] / sum, xyz[1] / sum, u, v);
    // The nearest point of the locus, found along the reciprocal temperature where it's evenly spread.
    const auto distance = [&](double mired) {
        double lu, lv, nu, nv;
        locus(1e6 / mired, lu, lv, nu, nv);
        return std::hypot(u - lu, v - lv);
    };
    double lo = 1e6 / 25000, hi = 1e6 / 1667;
    double best = lo, bestDistance = distance(lo);
    for (double m = lo; m <= hi; m += 2)
        if (const double d = distance(m); d < bestDistance) best = m, bestDistance = d;
    lo = std::max(1e6 / 25000, best - 2), hi = std::min(1e6 / 1667, best + 2);
    for (int i = 0; i < 40; ++i) {
        const double a = lo + (hi - lo) * 0.382, b = lo + (hi - lo) * 0.618;
        if (distance(a) < distance(b)) hi = b;
        else lo = a;
    }
    kelvin = 1e6 / ((lo + hi) / 2);
    double lu, lv, nu, nv;
    locus(kelvin, lu, lv, nu, nv);
    tint = -((u - lu) * nu + (v - lv) * nv) * tintPerDuv;
}

std::optional<Settings> asShot(const QString& path) {
    Settings settings;
#ifdef PE_HAS_LIBRAW
    OpenRaw& open = openRaw();
    QMutexLocker locker(&open.lock);
    libraw_data_t* raw = rawFor(open, path);
    if (!raw) return std::nullopt;
    const Camera& camera = open.camera;
    if (camera.valid) {
        double light[3];
        lightOfMultipliers(camera, camera.asShot, light);
        double kelvin = 5500, tint = 0;
        temperatureOf(light, kelvin, tint);
        settings.asShotTemperature = std::round(std::clamp(kelvin, Settings::temperatureMin, Settings::temperatureMax));
        settings.asShotTint = std::round(std::clamp(tint, Settings::tintMin, Settings::tintMax));
    }
    settings.supportsNoiseReduction = true;
    settings.supportsHighlightRecovery = true;
#else
    // Windows' codec doesn't say the camera's white balance: the as-shot picture is taken as daylight.
    if (!QFile::exists(path)) return std::nullopt;
#endif
    settings.reset();
    return settings;
}

QImage adjusted(const QImage& asShot, const Settings& raw) {
    const Settings settings = raw.clamped();
    if (asShot.isNull()) return {};
    double from[3], to[3], gain[3];
    whiteOf(settings.asShotTemperature, settings.asShotTint, from);
    whiteOf(settings.temperature, settings.tint, to);
    const double exposure = std::pow(2.0, settings.exposure);
    for (int c = 0; c < 3; ++c) gain[c] = from[c] / to[c] * exposure;
    QImage image = asShot.convertToFormat(QImage::Format_RGBA64_Premultiplied);
    for (int y = 0; y < image.height(); ++y) {
        auto* row = reinterpret_cast<quint16*>(image.scanLine(y));
        for (int x = 0; x < image.width() * 4; x += 4) {
            const double alpha = row[x + 3] / 65535.0;
            if (alpha <= 0) continue;
            double rgb[3];
            for (int c = 0; c < 3; ++c) rgb[c] = toSrgb(toLinear(row[x + c] / 65535.0 / alpha) * gain[c]);
            applyBoost(rgb, settings.boost);
            for (int c = 0; c < 3; ++c) row[x + c] = quint16(std::lround(std::clamp(rgb[c], 0.0, 1.0) * alpha * 65535));
        }
    }
    return image;
}

QImage develop(const QString& path, const Settings& requested, int limit) {
    const Settings settings = requested.clamped();
#ifdef PE_HAS_LIBRAW
    OpenRaw& open = openRaw();
    QMutexLocker locker(&open.lock);
    libraw_data_t* raw = rawFor(open, path);
    if (!raw) return {};
    libraw_output_params_t& p = raw->params;
    p.output_bps = 16;
    p.output_color = 1; // sRGB.
    p.no_auto_bright = 1; // Exposure as chosen, not stretched to the brightest pixels.
    // A preview from a quarter of the pixels, when that's still more than it shows.
    p.half_size = limit > 0 && std::min(raw->sizes.width, raw->sizes.height) / 2 >= limit ? 1 : 0;
    if (settings.temperature == settings.asShotTemperature && settings.tint == settings.asShotTint) {
        p.use_camera_wb = 1;
        for (float& m : p.user_mul) m = 0;
    } else {
        p.use_camera_wb = 0;
        if (open.camera.valid) multipliersFor(open.camera, settings.temperature, settings.tint, p.user_mul);
    }
    // Brighter in the file's own range (LibRaw takes ¼–8 times, keeping highlights); darker than that afterwards.
    const double shift = std::pow(2.0, settings.exposure);
    p.exp_correc = settings.exposure != 0 ? 1 : 0;
    p.exp_shift = float(std::clamp(shift, 0.25, 8.0));
    p.exp_preser = 0.8f;
    p.highlight = settings.highlightRecovery ? 2 : 0;
    p.threshold = float(settings.noiseReduction * 800);
    QImage image;
    if (libraw_dcraw_process(raw) == LIBRAW_SUCCESS) {
        int error = 0;
        if (libraw_processed_image_t* processed = libraw_dcraw_make_mem_image(raw, &error)) {
            if (processed->type == LIBRAW_IMAGE_BITMAP && processed->colors == 3 && processed->bits == 16)
                image = fromMemImage(processed->data, processed->width, processed->height);
            libraw_dcraw_clear_mem(processed);
        }
    }
    locker.unlock();
    return limited(finished(image, shift / std::clamp(shift, 0.25, 8.0), settings.boost), limit);
#else
    const ImageImport::Result decoded = ImageImport::decode(path, std::nullopt, DocumentLimits::maxSurfacePixels);
    if (decoded.pictures.isEmpty()) return {};
    return adjusted(limited(decoded.pictures.last().image, limit), settings);
#endif
}

} // namespace pe::RawDevelop
