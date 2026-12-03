#version 440

// The canvas as the original draws it (EditorCanvas.swift): the surround, the document's soft shadow, its
// checkerboard, and the flattened document on top. All colors are premultiplied sRGB values from the tokens.

layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform Canvas {
    vec4 docRect;     // x, y, width, height of the document in framebuffer pixels (top-left origin)
    vec4 surround;
    vec4 checkerBase;
    vec4 checkerAlternate;
    vec4 shadowColor; // rgb and opacity
    vec4 params;      // x: checker square, y: shadow offset, z: shadow blur (all in framebuffer pixels), w: unused
    vec4 frame;       // x, y: framebuffer size; z: 1 when the framebuffer's y axis points up
} u;

layout(binding = 1) uniform sampler2D documentImage;

// Abramowitz and Stegun 7.1.26, plenty for a shadow.
float erfApprox(float x)
{
    float s = sign(x);
    x = abs(x);
    float t = 1.0 / (1.0 + 0.3275911 * x);
    float y = 1.0 - (((((1.061405429 * t - 1.453152027) * t) + 1.421413741) * t - 0.284496736) * t + 0.254829592) * t * exp(-x * x);
    return s * y;
}

// Coverage of a rectangle blurred with a Gaussian of `sigma`.
float blurredBox(vec2 p, vec2 lo, vec2 hi, float sigma)
{
    float k = 1.0 / (sqrt(2.0) * sigma);
    vec2 a = vec2(erfApprox((p.x - lo.x) * k) - erfApprox((p.x - hi.x) * k),
                  erfApprox((p.y - lo.y) * k) - erfApprox((p.y - hi.y) * k));
    return 0.25 * a.x * a.y;
}

void main()
{
    vec2 p = gl_FragCoord.xy;
    if (u.frame.z > 0.5)
        p.y = u.frame.y - p.y;

    vec4 color = u.surround;

    // The shadow: the document's rectangle moved down and blurred (sigma is half the blur, as Core Image's).
    vec2 lo = u.docRect.xy + vec2(0.0, u.params.y);
    vec2 hi = lo + u.docRect.zw;
    float shadow = blurredBox(p, lo, hi, max(u.params.z * 0.5, 0.5));
    color.rgb = mix(color.rgb, u.shadowColor.rgb, u.shadowColor.a * shadow);

    vec2 local = p - u.docRect.xy;
    if (local.x >= 0.0 && local.y >= 0.0 && local.x < u.docRect.z && local.y < u.docRect.w) {
        // Squares from the document's top-left corner; even (row + column) gets the alternate tone.
        vec2 cell = floor(local / u.params.x);
        vec4 checker = mod(cell.x + cell.y, 2.0) < 0.5 ? u.checkerAlternate : u.checkerBase;
        vec2 uv = local / u.docRect.zw;
        // Square pixels when zoomed in come from a nearest-neighbour sampler bound instead of the smooth one.
        vec4 pixel = texture(documentImage, uv);
        color = pixel + checker * (1.0 - pixel.a);
    }
    fragColor = vec4(color.rgb, 1.0);
}
