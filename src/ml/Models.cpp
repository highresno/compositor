#include "ml/Models.h"
#include "document/LightEffects.h"

#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#ifdef PE_HAS_ONNXRUNTIME
#include <onnxruntime_cxx_api.h>
#endif

namespace pe::ml {

namespace {

std::mutex lock;
QString directoryOverride;
std::map<Model, QUrl> urlOverrides;

} // namespace

QString modelName(Model model) { return model == Model::Subject ? QStringLiteral("Subject") : QStringLiteral("Depth"); }

QString fileName(Model model) {
    return model == Model::Subject ? QStringLiteral("birefnet-lite.onnx") : QStringLiteral("depth-anything-v2-small.onnx");
}

QUrl downloadUrl(Model model) {
    {
        std::lock_guard guard(lock);
        if (const auto it = urlOverrides.find(model); it != urlOverrides.end()) return it->second;
    }
    return model == Model::Subject ? QUrl(QStringLiteral("https://huggingface.co/onnx-community/BiRefNet_lite-ONNX/resolve/main/onnx/model.onnx"))
                                   : QUrl(QStringLiteral("https://huggingface.co/onnx-community/depth-anything-v2-small/resolve/main/onnx/model.onnx"));
}

void setDownloadUrl(Model model, const QUrl& url) {
    std::lock_guard guard(lock);
    if (url.isEmpty()) urlOverrides.erase(model);
    else urlOverrides[model] = url;
}

qint64 approximateSize(Model model) { return model == Model::Subject ? 224'000'000 : 99'000'000; }

QString modelDirectory() {
    std::lock_guard guard(lock);
    if (!directoryOverride.isEmpty()) return directoryOverride;
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)).filePath(QStringLiteral("models"));
}

void setModelDirectory(const QString& directory) {
    std::lock_guard guard(lock);
    directoryOverride = directory;
}

QString modelPath(Model model) { return QDir(modelDirectory()).filePath(fileName(model)); }

bool isInstalled(Model model) {
    const QFileInfo file(modelPath(model));
    return file.isFile() && file.size() > 0;
}

#ifdef PE_HAS_ONNXRUNTIME

bool isAvailable() { return true; }

namespace {

Ort::Env& environment() {
    static Ort::Env env(ORT_LOGGING_LEVEL_WARNING, "PhotoEditor");
    return env;
}

struct Loaded {
    QString path;
    qint64 modified = 0;
    std::unique_ptr<Ort::Session> session;
};

// The loaded sessions and each model's last answer, which the panel's slider steps ask for again and again.
struct Remembered {
    qint64 key = 0;
    QSize size;
    QImage answer;
};
std::mutex sessionsLock;
std::map<Model, Loaded> sessions;
std::map<Model, Remembered> answers;

Ort::Session* sessionFor(Model model) {
    const QString path = modelPath(model);
    const QFileInfo file(path);
    if (!file.isFile()) return nullptr;
    Loaded& loaded = sessions[model];
    const qint64 modified = file.lastModified().toMSecsSinceEpoch();
    if (loaded.session && loaded.path == path && loaded.modified == modified) return loaded.session.get();
    Ort::SessionOptions options;
    options.SetIntraOpNumThreads(int(std::max(1u, std::thread::hardware_concurrency())));
    options.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
#ifdef _WIN32
    const std::wstring name = path.toStdWString();
#else
    const std::string name = QFile::encodeName(path).toStdString();
#endif
    loaded.session = std::make_unique<Ort::Session>(environment(), name.c_str(), options);
    loaded.path = path;
    loaded.modified = modified;
    return loaded.session.get();
}

// The size the model takes: its own when fixed, otherwise the picture's shape at `longest` on its longer side, in
// steps of `step` (Depth Anything's patches are 14 pixels).
QSize inputSize(const std::vector<int64_t>& shape, QSize picture, int longest, int step) {
    if (shape.size() == 4 && shape[2] > 0 && shape[3] > 0) return QSize(int(shape[3]), int(shape[2]));
    const double scale = double(longest) / std::max(picture.width(), picture.height());
    const auto rounded = [step](double v) { return std::max(step, int(std::lround(v / step)) * step); };
    return QSize(rounded(picture.width() * scale), rounded(picture.height() * scale));
}

QImage infer(Model model, const QImage& picture) {
    Ort::Session* session = sessionFor(model);
    if (!session) return {};
    Ort::AllocatorWithDefaultOptions allocator;
    const std::string inputName = session->GetInputNameAllocated(0, allocator).get();
    const std::string outputName = session->GetOutputNameAllocated(0, allocator).get();
    const std::vector<int64_t> shape = session->GetInputTypeInfo(0).GetTensorTypeAndShapeInfo().GetShape();
    const QSize size = model == Model::Subject ? inputSize(shape, picture.size(), 1024, 32) : inputSize(shape, picture.size(), 518, 14);
    // ImageNet's normalization, as both models were trained with; a clear pixel reads as black.
    const QImage scaled = picture.convertToFormat(QImage::Format_RGBA8888_Premultiplied)
                              .scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                              .convertToFormat(QImage::Format_RGBA8888);
    const float mean[3] = {0.485f, 0.456f, 0.406f}, deviation[3] = {0.229f, 0.224f, 0.225f};
    const size_t plane = size_t(size.width()) * size_t(size.height());
    std::vector<float> input(plane * 3);
    for (int y = 0; y < size.height(); ++y) {
        const uchar* row = scaled.constScanLine(y);
        for (int x = 0; x < size.width(); ++x) {
            const float alpha = row[x * 4 + 3] / 255.0f;
            for (int c = 0; c < 3; ++c)
                input[size_t(c) * plane + size_t(y) * size_t(size.width()) + size_t(x)] = (row[x * 4 + c] / 255.0f * alpha - mean[c]) / deviation[c];
        }
    }
    const std::array<int64_t, 4> dims{1, 3, size.height(), size.width()};
    const Ort::MemoryInfo memory = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    Ort::Value tensor = Ort::Value::CreateTensor<float>(memory, input.data(), input.size(), dims.data(), dims.size());
    const char* inputs[] = {inputName.c_str()};
    const char* outputs[] = {outputName.c_str()};
    std::vector<Ort::Value> result = session->Run(Ort::RunOptions{nullptr}, inputs, &tensor, 1, outputs, 1);
    if (result.empty() || !result[0].IsTensor()) return {};
    const std::vector<int64_t> out = result[0].GetTensorTypeAndShapeInfo().GetShape();
    if (out.size() < 2) return {};
    const int height = int(out[out.size() - 2]), width = int(out[out.size() - 1]);
    if (width <= 0 || height <= 0) return {};
    const float* values = result[0].GetTensorData<float>();
    const size_t count = size_t(width) * size_t(height);
    const auto [low, high] = std::minmax_element(values, values + count);
    QImage answer(width, height, QImage::Format_Grayscale8);
    for (int y = 0; y < height; ++y) {
        uchar* row = answer.scanLine(y);
        for (int x = 0; x < width; ++x) {
            const float v = values[size_t(y) * size_t(width) + size_t(x)];
            float level;
            if (model == Model::Subject) {
                // BiRefNet gives logits; a model that already gives 0–1 is read as it is.
                level = *low < 0 || *high > 1 ? 1 / (1 + std::exp(-v)) : v;
            } else {
                // Depth Anything's relative inverse depth: larger is nearer, spread over 0–1.
                level = *high > *low ? (v - *low) / (*high - *low) : 0.5f;
            }
            row[x] = uchar(std::clamp(int(std::lround(level * 255)), 0, 255));
        }
    }
    return answer.scaled(picture.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
}

} // namespace

QImage run(Model model, const QImage& picture) {
    if (picture.isNull() || !isInstalled(model)) return {};
    std::lock_guard guard(sessionsLock);
    Remembered& last = answers[model];
    if (last.key == picture.cacheKey() && last.size == picture.size() && !last.answer.isNull()) return last.answer;
    QImage answer;
    try {
        answer = infer(model, picture);
    } catch (const Ort::Exception&) {
        // A damaged or unexpected model: as if there were none.
        return {};
    }
    last = {picture.cacheKey(), picture.size(), answer};
    return answer;
}

#else

bool isAvailable() { return false; }
QImage run(Model, const QImage&) { return {}; }

#endif

void install() {
    if (!isAvailable()) return;
    SubjectFinder::setSubjectFinder([](const QImage& picture) { return run(Model::Subject, picture); },
                                    [] { return isInstalled(Model::Subject); });
    SubjectFinder::setDepthFinder([](const QImage& picture) { return run(Model::Depth, picture); }, [] { return isInstalled(Model::Depth); });
}

} // namespace pe::ml
