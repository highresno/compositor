#include "document/BlendMath.h"

#include <algorithm>
#include <cmath>

namespace pe {

namespace {

float clamp01(float v) { return std::clamp(v, 0.0f, 1.0f); }

float colorDodge(float b, float s) {
    if (b <= 0) return 0;
    if (s >= 1) return 1;
    return std::min(1.0f, b / (1 - s));
}

float colorBurn(float b, float s) {
    if (b >= 1) return 1;
    if (s <= 0) return 0;
    return 1 - std::min(1.0f, (1 - b) / s);
}

float hardLight(float b, float s) {
    return s <= 0.5f ? b * 2 * s : 1 - (1 - b) * (1 - (2 * s - 1));
}

float softLight(float b, float s) {
    if (s <= 0.5f) return b - (1 - 2 * s) * b * (1 - b);
    const float d = b <= 0.25f ? ((16 * b - 12) * b + 4) * b : std::sqrt(b);
    return b + (2 * s - 1) * (d - b);
}

float vividLight(float b, float s) {
    return s <= 0.5f ? colorBurn(b, 2 * s) : colorDodge(b, 2 * (s - 0.5f));
}

float linearLight(float b, float s) { return clamp01(b + 2 * s - 1); }

float pinLight(float b, float s) {
    return s <= 0.5f ? std::min(b, 2 * s) : std::max(b, 2 * (s - 0.5f));
}

float hardMix(float b, float s) { return vividLight(b, s) < 0.5f ? 0.0f : 1.0f; }

float divide(float b, float s) {
    if (s <= 0) return b > 0 ? 1.0f : 0.0f;
    return clamp01(b / s);
}

template <typename F>
Rgb each(Rgb b, Rgb s, F f) {
    return {f(b.r, s.r), f(b.g, s.g), f(b.b, s.b)};
}

// Non-separable helpers (W3C Compositing and Blending Level 1).
float lum(Rgb c) { return 0.3f * c.r + 0.59f * c.g + 0.11f * c.b; }

Rgb clipColor(Rgb c) {
    const float l = lum(c);
    const float n = std::min({c.r, c.g, c.b});
    const float x = std::max({c.r, c.g, c.b});
    if (n < 0) c = {l + (c.r - l) * l / (l - n), l + (c.g - l) * l / (l - n), l + (c.b - l) * l / (l - n)};
    if (x > 1) c = {l + (c.r - l) * (1 - l) / (x - l), l + (c.g - l) * (1 - l) / (x - l), l + (c.b - l) * (1 - l) / (x - l)};
    return c;
}

Rgb setLum(Rgb c, float l) {
    const float d = l - lum(c);
    return clipColor({c.r + d, c.g + d, c.b + d});
}

float sat(Rgb c) { return std::max({c.r, c.g, c.b}) - std::min({c.r, c.g, c.b}); }

Rgb setSat(Rgb c, float s) {
    float* channels[3] = {&c.r, &c.g, &c.b};
    std::sort(channels, channels + 3, [](float* a, float* b) { return *a < *b; });
    float& mn = *channels[0];
    float& mid = *channels[1];
    float& mx = *channels[2];
    if (mx > mn) {
        mid = (mid - mn) * s / (mx - mn);
        mx = s;
    } else {
        mid = mx = 0;
    }
    mn = 0;
    return c;
}

} // namespace

Rgb blendColors(BlendMode mode, Rgb b, Rgb s) {
    switch (mode) {
    case BlendMode::Normal: return s;
    case BlendMode::Darken: return each(b, s, [](float x, float y) { return std::min(x, y); });
    case BlendMode::Multiply: return each(b, s, [](float x, float y) { return x * y; });
    case BlendMode::ColorBurn: return each(b, s, colorBurn);
    case BlendMode::LinearBurn: return each(b, s, [](float x, float y) { return clamp01(x + y - 1); });
    case BlendMode::Lighten: return each(b, s, [](float x, float y) { return std::max(x, y); });
    case BlendMode::Screen: return each(b, s, [](float x, float y) { return x + y - x * y; });
    case BlendMode::ColorDodge: return each(b, s, colorDodge);
    case BlendMode::LinearDodge: return each(b, s, [](float x, float y) { return clamp01(x + y); });
    case BlendMode::Overlay: return each(b, s, [](float x, float y) { return hardLight(y, x); });
    case BlendMode::SoftLight: return each(b, s, softLight);
    case BlendMode::HardLight: return each(b, s, hardLight);
    case BlendMode::VividLight: return each(b, s, vividLight);
    case BlendMode::LinearLight: return each(b, s, linearLight);
    case BlendMode::PinLight: return each(b, s, pinLight);
    case BlendMode::HardMix: return each(b, s, hardMix);
    case BlendMode::Difference: return each(b, s, [](float x, float y) { return std::abs(x - y); });
    case BlendMode::Exclusion: return each(b, s, [](float x, float y) { return x + y - 2 * x * y; });
    case BlendMode::Subtract: return each(b, s, [](float x, float y) { return clamp01(x - y); });
    case BlendMode::Divide: return each(b, s, divide);
    case BlendMode::Hue: return setLum(setSat(s, sat(b)), lum(b));
    case BlendMode::Saturation: return setLum(setSat(b, sat(s)), lum(b));
    case BlendMode::Color: return setLum(s, lum(b));
    case BlendMode::Luminosity: return setLum(b, lum(s));
    }
    return s;
}

void blendPixel(BlendMode mode, const float source[4], float backdrop[4]) {
    const float as = source[3];
    if (as <= 0) return;
    const float ab = backdrop[3];
    if (mode == BlendMode::Normal || ab <= 0) {
        for (int i = 0; i < 4; ++i) backdrop[i] = source[i] + backdrop[i] * (1 - as);
        return;
    }
    const Rgb s{source[0] / as, source[1] / as, source[2] / as};
    const Rgb b{backdrop[0] / ab, backdrop[1] / ab, backdrop[2] / ab};
    const Rgb mixed = blendColors(mode, b, s);
    // Where the backdrop is partly transparent, the source shows through unblended (W3C 5.8).
    const float blended[3] = {mixed.r, mixed.g, mixed.b};
    const float straight[3] = {s.r, s.g, s.b};
    for (int i = 0; i < 3; ++i) {
        const float result = (1 - ab) * straight[i] + ab * clamp01(blended[i]);
        backdrop[i] = as * result + backdrop[i] * (1 - as);
    }
    backdrop[3] = as + ab * (1 - as);
}

} // namespace pe
