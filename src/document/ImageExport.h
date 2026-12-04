#pragma once

#include "document/Cmyk.h"
#include "document/Document.h"

#include <QByteArray>
#include <QColor>
#include <QImage>
#include <QList>
#include <QString>
#include <QUuid>

namespace pe {

// File › Export As (ExportAsSheet.swift, ImageExporter.swift): the flattened canvas written as an image file, at any
// size, previewed as it's written.
enum class ExportFormat { PNG, JPEG, TIFF, PDF, ChannelPack, GIF, PSD, EXR, SVG, AI, EPS };

QString exportFormatName(ExportFormat format);    // "PNG", "Channel Pack", …
QString exportFormatExtension(ExportFormat format); // "png", "jpg", …
std::optional<ExportFormat> exportFormatNamed(const QString& name);
// The formats Export As offers, in its order: JPEG and PNG side by side, the rest in a menu.
QList<ExportFormat> exportFormats();
// SVG, Illustrator and EPS keep paths as paths (VectorExport.h); so does a PDF of a document with paths.
bool keepsPaths(ExportFormat format);
// The formats that can be written in CMYK.
bool takesCmyk(ExportFormat format);
// A GIF layer animates the export (the top one plays); without one it's a single frame of the canvas.
bool canExportGif(const Document& document);
// Export As's line about a GIF: "12 frames · 1.2 s", or "1 frame · Still canvas".
QString gifSummary(const Document& document);
// OpenEXR keeps HDR layers' light brighter than white: offered when there are some.
bool canExportExr(const Document& document);

// Channel Pack (ChannelPack.swift): a game texture's red, green, blue and alpha, each from a layer read as grayscale,
// or solid black or white.
struct ChannelSource {
    enum Kind { Black, White, Layer } kind = Black;
    QUuid layer;
    friend bool operator==(const ChannelSource&, const ChannelSource&) = default;
};

struct ExportSettings {
    ExportFormat format = ExportFormat::PNG;
    int width = 0, height = 0;
    double quality = 0.85;             // JPEG.
    QColor background = Qt::white;     // JPEG and PDF fill transparency with it.
    QList<ChannelSource> channels;     // Channel Pack: red, green, blue, alpha.
    // In this CMYK profile's inks, for print (JPEG, TIFF and PDF), over the background; none for RGB.
    std::optional<CmykProfile> cmyk;
    bool sixteenBit = false;        // PNG: the 16-bit layers' full precision.
    bool gifLoopsForever = true;    // GIF: plays on and on, or once.
    bool gifKeepsTransparency = true; // GIF: clear pixels stay clear; otherwise they're filled with the background.
    friend bool operator==(const ExportSettings&, const ExportSettings&) = default;
};

struct ExportResult {
    QByteArray data;
    QImage preview; // What was written, as it looks: a JPEG decoded with its artifacts, a PDF on its background.
    QString error;  // Empty when it worked.
};

namespace ImageExport {
// Both sides of a scaled export, within the limits, keeping the canvas's proportions.
QSize scaledSize(QSize canvas, double scale);
// The scale that keeps an export within maxSide a side and maxSurfacePixels.
double largestScale(QSize canvas);
// A channel's source when none has been chosen: a layer named for it (R, Red, …), otherwise black, or white for alpha.
ChannelSource defaultChannelSource(int channel, const Document& document);
// Writes `flattened` (the document as the canvas shows it) or, for Channel Pack, the layers of `document`.
ExportResult encode(const Document& document, const QImage& flattened, const ExportSettings& settings);
// The encoders, exposed for tests: straight (not premultiplied) RGBA kept exactly, color under clear pixels too.
QByteArray straightPng(const QImage& rgba, double resolution);
QByteArray tiff(const QImage& image, double resolution);
// `document` with only `id` showing: it and the folders it's in shown, what's inside it as it is, every other layer
// hidden (ChannelPack.isolating).
Document isolating(const QUuid& id, const Document& document);
// Export Layers as PNGs: the layer `id` alone, as it looks in the document, trimmed to its pixels. Empty when it has
// none, as an empty layer or an adjustment.
QByteArray layerPng(const Document& document, const QUuid& id);
// A layer's red, green, blue and alpha as opaque gray images of its size; color is unpremultiplied first, so it's lost
// where alpha is 0 (Split Channels).
QList<QImage> splitChannels(const QImage& image);
} // namespace ImageExport

} // namespace pe
