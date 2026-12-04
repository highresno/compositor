#pragma once

#include <QByteArray>
#include <QImage>
#include <QString>

#include <memory>

// HDR layers (DeepLayers.swift, ImageImporter.swift, from Compositor, MIT): pictures with light brighter than white,
// from OpenEXR and Radiance HDR files, kept as OpenEXR beside a 16-bit copy that shows and edits as any layer's pixels
// do. A layer stays HDR until its pixels change (moving, scaling and every appearance change keep it); a project
// saves it as images/<UUID>.exr (format version 13 on).
namespace pe::Hdr {

// Whether this build reads and writes OpenEXR (TinyEXR).
bool available();

struct Decoded {
    QImage display;                       // RGBA64 premultiplied sRGB, brighter than white clipped.
    std::shared_ptr<const QByteArray> exr; // The picture as OpenEXR: the file's own bytes, or the Radiance file's light.
    QString error;
};

// A project layer's OpenEXR (docs/project-format.md, version 13): half floats in extended sRGB, white 1, kept as they
// are. One that never goes brighter than white comes back without `exr`, a 16-bit layer.
Decoded fromProjectExr(const QByteArray& data);
// An .exr file to import, in linear light as OpenEXR files are, or a Radiance .hdr (RGBE): brought to extended sRGB
// as a project keeps it.
Decoded importExr(const QByteArray& data);
Decoded importRadiance(const QByteArray& data);

// A project layer's OpenEXR as premultiplied extended sRGB floats (Format_RGBA32FPx4_Premultiplied), for HDR merges.
QImage floatImage(const QByteArray& exr);
// Export As › OpenEXR: a merge in extended sRGB written in linear light, as OpenEXR files are.
QByteArray exportExr(const QImage& image, QString* error = nullptr);

// An HDR layer whose pixels were painted on: its light kept wherever the 8-bit pixels are as `before` (the copy shown
// of `exr`), and `after`'s pixels elsewhere (deep_take_painted_hdr). Null when no light past white is left, or the
// sizes differ.
std::shared_ptr<const QByteArray> repainted(const QByteArray& exr, const QImage& before, const QImage& after);

bool isExr(const QByteArray& data);
bool isRadiance(const QByteArray& data);

// RGBA floats (premultiplied, rows packed) as a half-float OpenEXR, and back.
QByteArray encodeExr(const float* rgba, int width, int height, QString* error = nullptr);
bool decodeExr(const QByteArray& data, std::vector<float>& rgba, int& width, int& height, QString* error = nullptr);

} // namespace pe::Hdr
