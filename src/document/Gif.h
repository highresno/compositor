#pragma once

#include "document/Document.h"

#include <QImage>
#include <QList>

#include <optional>

namespace pe {

// Animated GIF layers (GIFAnimation.swift, EditorSession+GIF.swift): one layer whose frames show in a strip under the
// canvas. The layer's "gif" record and its files are kept as the original writes them (the source .gif, edited frames
// as "<id>.frame-<n>.png"); the layer's own image is always the frame selected, which painting and filters change.
namespace Gif {

constexpr int maxFrames = 4096;
constexpr double minimumDelay = 0.02, maximumDelay = 655.35, defaultDelay = 0.1;

struct Frame {
    int index = 0;       // The frame's identity: the source frame's number, or a new one for a copy.
    int sourceIndex = 0; // Which frame of the source .gif it shows (when not painted).
    double delay = 0.1;  // Seconds, as it plays.
    double ownDelay = 0.1; // The GIF's own delay, or the one set for just this frame.
};

bool isAnimated(const Layer& layer);
QList<Frame> frames(const Layer& layer);
int selectedFrame(const Layer& layer);
bool uniformTiming(const Layer& layer);
double uniformDelay(const Layer& layer);

// A frame's pixels on the layer's grid: its painted pixels, or the source's frame.
QImage frameImage(const Layer& layer, int index);
QImage thumbnail(const Layer& layer, int index, int side);

// The layer's image, if painted since its frame was shown, kept as that frame's pixels. Call before any change below.
void storeSelected(Layer& layer);
bool select(Layer& layer, int index);
// A copy right after `index`, selected; its identity is returned.
std::optional<int> duplicate(Layer& layer, int index);
bool remove(Layer& layer, int index);
// One delay for every frame (`uniform`), or each frame's own.
void setTiming(Layer& layer, bool uniform, double seconds);

// An animated GIF as a layer, its first frame showing; nullopt (with `error`) when it isn't one or can't be read.
std::optional<Layer> makeLayer(const QByteArray& gif, const QString& name, QString* error);

// GIF89a: frames of straight RGBA, each with its delay; looped forever. Colors are reduced to 256 a frame, and pixels
// under half alpha become transparent.
QByteArray encode(const QList<QImage>& frames, const QList<double>& delays, bool loopsForever = true);

} // namespace Gif

} // namespace pe
