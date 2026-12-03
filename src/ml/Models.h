#pragma once

#include <QImage>
#include <QString>
#include <QUrl>

// The machine-learning models that stand in for the original's Apple Vision subject masks and its downloaded depth
// model (DepthModel.swift): BiRefNet (MIT) finds the subject, Depth Anything V2 Small (Apache-2.0) the depth, both run
// by ONNX Runtime (MIT) and downloaded the first time they're needed. Built without ONNX Runtime, none is available and
// the filters fall back on the layer's own transparency.
namespace pe::ml {

enum class Model { Subject, Depth };

// Whether this build can run models at all.
bool isAvailable();
QString modelName(Model model);   // "Subject", "Depth", for the interface.
QString fileName(Model model);    // Its file in the models folder.
QUrl downloadUrl(Model model);
void setDownloadUrl(Model model, const QUrl& url); // Another source, for tests; empty restores the usual one.
qint64 approximateSize(Model model); // In bytes, for progress before the server says.
// Where the models live: the app's data folder, or another set for tests.
QString modelDirectory();
void setModelDirectory(const QString& directory);
QString modelPath(Model model);
bool isInstalled(Model model);
// The model's answer for `picture`, a Grayscale8 image of its size: white over the subject, or white nearest. Null
// when the model isn't installed or fails. The last answer per model is kept, so the same picture is quick again.
QImage run(Model model, const QImage& picture);
// Hands the models to SubjectFinder, which asks them when they're installed.
void install();

} // namespace pe::ml
