#include "document/ProjectStore.h"

#include "document/Hdr.h"
#include "document/SmartObject.h"

#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QImageWriter>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSet>
#include <cmath>

namespace pe::ProjectStore {

namespace {

const QString kFormat = QStringLiteral("com.compositor.project");

// Messages as the original shows them.
QString invalidMessage() { return QStringLiteral("This is not a valid Compositor project, or its metadata is damaged."); }
QString missingImageMessage() {
    return QStringLiteral("An image inside the project is missing or damaged. The current document has not been replaced.");
}
QString tooLargeMessage() { return QStringLiteral("This project exceeds the supported canvas, layer or file-size limits."); }
QString versionMessage(int version) {
    return QStringLiteral("This project uses format version %1. This app supports versions 1–%2 and 27.").arg(version).arg(currentVersion);
}

bool supportedVersion(int version) { return (version >= 1 && version <= currentVersion) || version == 27; }

// Every field the model reads; the rest of a layer record is kept in Layer::extra.
const QSet<QString> kLayerKeys = {
    QStringLiteral("id"), QStringLiteral("name"), QStringLiteral("isVisible"), QStringLiteral("transform"),
    QStringLiteral("imageFile"), QStringLiteral("parentID"), QStringLiteral("isGroup"), QStringLiteral("opacity"),
    QStringLiteral("blendMode"), QStringLiteral("maskFile"), QStringLiteral("maskEnabled"), QStringLiteral("maskSourceID"),
    QStringLiteral("maskPlacement"), QStringLiteral("maskLinked"), QStringLiteral("smartObject"),
};
const QSet<QString> kDocumentKeys = {
    QStringLiteral("format"), QStringLiteral("version"), QStringLiteral("colorSpace"), QStringLiteral("resolution"),
    QStringLiteral("documentID"), QStringLiteral("width"), QStringLiteral("height"), QStringLiteral("activeLayerID"),
    QStringLiteral("layers"), QStringLiteral("guides"),
};

std::optional<QUuid> parseUuid(const QJsonValue& value) {
    if (!value.isString()) return std::nullopt;
    const QUuid id = QUuid::fromString(value.toString());
    if (id.isNull()) return std::nullopt;
    return id;
}

bool finite(double v) { return std::isfinite(v); }

std::optional<QPointF> parsePair(const QJsonValue& value) {
    const QJsonArray array = value.toArray();
    if (array.size() != 2 || !array[0].isDouble() || !array[1].isDouble()) return std::nullopt;
    return QPointF(array[0].toDouble(), array[1].toDouble());
}

std::optional<LayerTransform> parseTransform(const QJsonValue& value) {
    const QJsonObject json = value.toObject();
    const auto origin = parsePair(json.value(QStringLiteral("origin")));
    const auto size = parsePair(json.value(QStringLiteral("size")));
    if (!origin || !size) return std::nullopt;
    LayerTransform t;
    t.origin = *origin;
    t.size = QSizeF(size->x(), size->y());
    t.rotation = json.value(QStringLiteral("rotation")).toDouble(0);
    t.flipX = json.value(QStringLiteral("flipX")).toBool(false);
    t.flipY = json.value(QStringLiteral("flipY")).toBool(false);
    if (json.contains(QStringLiteral("sampling"))) {
        const auto sampling = samplingFromName(json.value(QStringLiteral("sampling")).toString());
        if (!sampling) return std::nullopt;
        t.sampling = *sampling;
    }
    if (!t.isValid()) return std::nullopt;
    return t;
}

QJsonObject transformJson(const LayerTransform& t) {
    return QJsonObject{
        {QStringLiteral("origin"), QJsonArray{t.origin.x(), t.origin.y()}},
        {QStringLiteral("size"), QJsonArray{t.size.width(), t.size.height()}},
        {QStringLiteral("rotation"), t.rotation},
        {QStringLiteral("flipX"), t.flipX},
        {QStringLiteral("flipY"), t.flipY},
        {QStringLiteral("sampling"), samplingName(t.sampling)},
    };
}

// A file directly inside images/, read only if it is a plain file within the package and not too large.
std::optional<QByteArray> readAsset(const QDir& images, const QString& name, QString& error) {
    if (name.isEmpty() || name.contains(u'/') || name.contains(u'\\') || name.startsWith(u'.')) {
        error = invalidMessage();
        return std::nullopt;
    }
    const QFileInfo info(images.filePath(name));
    if (!info.exists() || !info.isFile() || info.isSymLink()) {
        error = missingImageMessage();
        return std::nullopt;
    }
    if (info.size() > DocumentLimits::maxAssetBytes) {
        error = tooLargeMessage();
        return std::nullopt;
    }
    QFile file(info.filePath());
    if (!file.open(QIODevice::ReadOnly)) {
        error = missingImageMessage();
        return std::nullopt;
    }
    return file.readAll();
}

QImage decodePng(const QByteArray& data, bool mask) {
    QBuffer buffer;
    buffer.setData(data);
    QImageReader reader(&buffer, "png");
    reader.setAutoTransform(false);
    QImage image = reader.read();
    if (image.isNull()) return {};
    if (mask) return image.convertToFormat(QImage::Format_Grayscale8);
    // 16-bit PNGs (version 12) keep their depth; everything else is 8-bit premultiplied RGBA.
    const bool deep = image.depth() > 32;
    return image.convertToFormat(deep ? QImage::Format_RGBA64_Premultiplied : QImage::Format_RGBA8888_Premultiplied);
}

QByteArray encodePng(const QImage& image, bool mask) {
    QByteArray data;
    QBuffer buffer(&data);
    buffer.open(QIODevice::WriteOnly);
    QImageWriter writer(&buffer, "png");
    QImage out = mask ? image.convertToFormat(QImage::Format_Grayscale8)
                      : image.convertToFormat(image.depth() > 32 ? QImage::Format_RGBA64 : QImage::Format_RGBA8888);
    if (!writer.write(out)) return {};
    return data;
}

// File names a layer's extra fields refer to (GIF sources and edited frames), so they travel with it.
QStringList extraFileNames(const QJsonObject& extra) {
    QStringList names;
    const QJsonObject gif = extra.value(QStringLiteral("gif")).toObject();
    if (const QString source = gif.value(QStringLiteral("sourceFile")).toString(); !source.isEmpty()) names << source;
    for (const QJsonValue& frame : gif.value(QStringLiteral("framePixels")).toArray()) {
        const QString file = frame.toObject().value(QStringLiteral("imageFile")).toString();
        if (!file.isEmpty()) names << file;
    }
    return names;
}

// Folders: parents exist and are folders, no cycles, at most 64 levels deep (LayerGroups.swift).
bool validHierarchy(const QList<Layer>& layers) {
    QHash<QUuid, const Layer*> byID;
    for (const Layer& layer : layers) byID.insert(layer.id, &layer);
    for (const Layer& layer : layers) {
        if (layer.isGroup && !layer.image.isNull()) return false;
        int depth = 0;
        QUuid parent = layer.parentID;
        while (!parent.isNull()) {
            const Layer* group = byID.value(parent);
            if (!group || !group->isGroup) return false;
            if (++depth > DocumentLimits::maxGroupDepth) return false;
            parent = group->parentID;
        }
    }
    return true;
}

// Clipping masks: the source is another, non-folder layer and the links don't form a cycle (at most 256 long).
bool validClipping(const QList<Layer>& layers) {
    QHash<QUuid, const Layer*> byID;
    for (const Layer& layer : layers) byID.insert(layer.id, &layer);
    for (const Layer& layer : layers) {
        QUuid source = layer.maskSourceID;
        int steps = 0;
        while (!source.isNull()) {
            const Layer* base = byID.value(source);
            if (!base || base->isGroup || base->id == layer.id || ++steps > 256) return false;
            source = base->maskSourceID;
        }
    }
    return true;
}

} // namespace

QString uuidString(const QUuid& id) {
    return id.toString(QUuid::WithoutBraces).toUpper();
}

namespace {

// Smart objects' contents already read, by id: instances share them.
using ContentsCache = QHash<QUuid, std::shared_ptr<const Document>>;

LoadResult loadPackage(const QString& packagePath, int depth, ContentsCache& cache) {
    LoadResult result;
    const QDir package(packagePath);
    if (!QFileInfo(packagePath).isDir()) {
        result.error = invalidMessage();
        return result;
    }
    QFile manifestFile(package.filePath(QStringLiteral("manifest.json")));
    if (!manifestFile.exists() || manifestFile.size() > DocumentLimits::maxManifestBytes) {
        result.error = manifestFile.exists() ? tooLargeMessage() : invalidMessage();
        return result;
    }
    if (!manifestFile.open(QIODevice::ReadOnly)) {
        result.error = invalidMessage();
        return result;
    }
    QJsonParseError parseError{};
    const QJsonDocument json = QJsonDocument::fromJson(manifestFile.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !json.isObject()) {
        result.error = invalidMessage();
        return result;
    }
    const QJsonObject root = json.object();
    if (root.value(QStringLiteral("format")).toString() != kFormat) {
        result.error = invalidMessage();
        return result;
    }
    const int version = root.value(QStringLiteral("version")).toInt(-1);
    if (!supportedVersion(version)) {
        result.error = versionMessage(version);
        return result;
    }
    if (root.value(QStringLiteral("colorSpace")).toString() != QLatin1String("sRGB")) {
        result.error = invalidMessage();
        return result;
    }

    Document doc;
    const auto docID = parseUuid(root.value(QStringLiteral("documentID")));
    doc.width = root.value(QStringLiteral("width")).toInt(0);
    doc.height = root.value(QStringLiteral("height")).toInt(0);
    if (!docID) {
        result.error = invalidMessage();
        return result;
    }
    doc.id = *docID;
    if (doc.width < 1 || doc.height < 1 || doc.width > DocumentLimits::maxSide || doc.height > DocumentLimits::maxSide) {
        result.error = tooLargeMessage();
        return result;
    }
    if (root.contains(QStringLiteral("resolution"))) {
        doc.resolution = root.value(QStringLiteral("resolution")).toDouble(-1);
        if (!finite(doc.resolution) || doc.resolution < 1 || doc.resolution > 9600) {
            result.error = invalidMessage();
            return result;
        }
    }
    for (auto it = root.begin(); it != root.end(); ++it)
        if (!kDocumentKeys.contains(it.key())) doc.extra.insert(it.key(), it.value());

    const QJsonArray records = root.value(QStringLiteral("layers")).toArray();
    if (records.size() > DocumentLimits::maxLayers) {
        result.error = tooLargeMessage();
        return result;
    }
    const QDir images(package.filePath(QStringLiteral("images")));
    QSet<QUuid> ids;
    for (const QJsonValue& value : records) {
        const QJsonObject record = value.toObject();
        Layer layer;
        const auto id = parseUuid(record.value(QStringLiteral("id")));
        const auto transform = parseTransform(record.value(QStringLiteral("transform")));
        layer.name = record.value(QStringLiteral("name")).toString();
        if (!id || !transform || ids.contains(*id) || layer.name.trimmed().isEmpty() || layer.name.toUtf8().size() > 16384) {
            result.error = invalidMessage();
            return result;
        }
        layer.id = *id;
        ids.insert(layer.id);
        layer.transform = *transform;
        layer.visible = record.value(QStringLiteral("isVisible")).toBool(true);
        layer.isGroup = record.value(QStringLiteral("isGroup")).toBool(false);
        if (record.contains(QStringLiteral("parentID"))) {
            const auto parent = parseUuid(record.value(QStringLiteral("parentID")));
            if (!parent || version < 2) {
                result.error = invalidMessage();
                return result;
            }
            layer.parentID = *parent;
        }
        if (layer.isGroup && version < 2) {
            result.error = invalidMessage();
            return result;
        }
        layer.opacity = record.value(QStringLiteral("opacity")).toDouble(1);
        if (record.contains(QStringLiteral("blendMode"))) {
            const auto mode = blendModeFromName(record.value(QStringLiteral("blendMode")).toString());
            if (!mode) {
                result.error = invalidMessage();
                return result;
            }
            layer.blendMode = *mode;
        }
        // Appearance from version 3; folders keep Normal and, before version 8, full opacity.
        if (!finite(layer.opacity) || layer.opacity < 0 || layer.opacity > 1 ||
            (version < 3 && (layer.opacity != 1 || layer.blendMode != BlendMode::Normal)) ||
            (layer.isGroup && (layer.blendMode != BlendMode::Normal || (version < 8 && layer.opacity != 1)))) {
            result.error = invalidMessage();
            return result;
        }
        if (record.contains(QStringLiteral("maskSourceID"))) {
            const auto source = parseUuid(record.value(QStringLiteral("maskSourceID")));
            if (!source || version < 5) {
                result.error = invalidMessage();
                return result;
            }
            layer.maskSourceID = *source;
        }

        const QString idText = uuidString(layer.id);
        const QString imageFile = record.value(QStringLiteral("imageFile")).toString();
        if (!imageFile.isEmpty()) {
            if (imageFile.endsWith(QLatin1String(".exr"))) {
                // An HDR layer (version 13 on): its OpenEXR kept as it is, and a 16-bit copy to show and edit.
                if (!Hdr::available()) {
                    result.error = QStringLiteral("This project has an HDR (OpenEXR) layer, which this build can't open.");
                    return result;
                }
                if (imageFile != idText + QStringLiteral(".exr") || layer.isGroup || version < 13) {
                    result.error = invalidMessage();
                    return result;
                }
                const auto data = readAsset(images, imageFile, result.error);
                if (!data) return result;
                Hdr::Decoded decoded = Hdr::fromProjectExr(*data);
                if (decoded.display.isNull()) {
                    result.error = missingImageMessage();
                    return result;
                }
                layer.image = decoded.display;
                if (decoded.exr) {
                    layer.hdr = decoded.exr;
                    layer.hdrImageKey = layer.image.cacheKey();
                }
            } else if (imageFile != idText + QStringLiteral(".png") || layer.isGroup) {
                result.error = invalidMessage();
                return result;
            } else {
                const auto data = readAsset(images, imageFile, result.error);
                if (!data) return result;
                layer.image = decodePng(*data, false);
                if (layer.image.isNull() || (layer.image.depth() > 32 && version < 12)) {
                    result.error = missingImageMessage();
                    return result;
                }
            }
            if (layer.image.width() > DocumentLimits::maxSide || layer.image.height() > DocumentLimits::maxSide) {
                result.error = tooLargeMessage();
                return result;
            }
        }

        const QString maskFile = record.value(QStringLiteral("maskFile")).toString();
        if (!maskFile.isEmpty()) {
            if (maskFile != idText + QStringLiteral(".mask.png") || version < (layer.isGroup ? 6 : 4)) {
                result.error = invalidMessage();
                return result;
            }
            const auto data = readAsset(images, maskFile, result.error);
            if (!data) return result;
            LayerMask mask;
            mask.pixels = decodePng(*data, true);
            mask.enabled = record.value(QStringLiteral("maskEnabled")).toBool(true);
            mask.linked = record.value(QStringLiteral("maskLinked")).toBool(true);
            if (record.contains(QStringLiteral("maskPlacement"))) {
                const auto placement = parseTransform(record.value(QStringLiteral("maskPlacement")));
                if (!placement || !placement->isValid()) {
                    result.error = invalidMessage();
                    return result;
                }
                mask.placement = *placement;
            }
            if (mask.pixels.isNull()) {
                result.error = missingImageMessage();
                return result;
            }
            layer.mask = mask;
        } else if (record.contains(QStringLiteral("maskEnabled")) || record.contains(QStringLiteral("maskPlacement"))) {
            result.error = invalidMessage();
            return result;
        }

        for (auto it = record.begin(); it != record.end(); ++it)
            if (!kLayerKeys.contains(it.key())) layer.extra.insert(it.key(), it.value());
        // A saved shape or text is what its pixels show.
        if ((layer.hasShape() || layer.hasText() || layer.extra.contains(QStringLiteral("vector"))) && !layer.image.isNull())
            layer.liveImageKey = layer.image.cacheKey();
        for (const QString& name : extraFileNames(layer.extra)) {
            const auto data = readAsset(images, name, result.error);
            if (!data) return result;
            layer.extraFiles.insert(name, *data);
        }
        if (record.contains(QStringLiteral("smartObject"))) {
            // A smart object: its contents a whole project of their own in images/<contents UUID>.comp, its image file
            // their picture (what older readers show).
            const QJsonObject smart = record.value(QStringLiteral("smartObject")).toObject();
            const auto contentID = parseUuid(smart.value(QStringLiteral("contentID")));
            const QString folder = smart.value(QStringLiteral("contents")).toString();
            if (!contentID || layer.isGroup || layer.hasAdjustment() || folder != uuidString(*contentID) + QStringLiteral(".comp")) {
                result.error = invalidMessage();
                return result;
            }
            std::shared_ptr<const Document> contents = cache.value(*contentID);
            if (!contents) {
                const QFileInfo info(images.filePath(folder));
                if (depth >= SmartObject::maxDepth) {
                    result.error = tooLargeMessage();
                    return result;
                }
                if (!info.isDir() || info.isSymLink()) {
                    result.error = missingImageMessage();
                    return result;
                }
                LoadResult inner = loadPackage(info.filePath(), depth + 1, cache);
                if (!inner.document) {
                    result.error = inner.error;
                    return result;
                }
                if (inner.document->id != *contentID) {
                    result.error = invalidMessage();
                    return result;
                }
                contents = std::make_shared<const Document>(std::move(*inner.document));
                cache.insert(*contentID, contents);
            }
            if (layer.image.isNull()) {
                SmartObject::setContents(layer, contents);
            } else {
                layer.smart = contents;
                layer.smartImageKey = layer.image.cacheKey();
            }
        }
        doc.layers.append(layer);
    }
    if (!validHierarchy(doc.layers) || !validClipping(doc.layers)) {
        result.error = invalidMessage();
        return result;
    }
    if (root.contains(QStringLiteral("activeLayerID"))) {
        const auto active = parseUuid(root.value(QStringLiteral("activeLayerID")));
        if (!active || !ids.contains(*active)) {
            result.error = invalidMessage();
            return result;
        }
        doc.activeLayerID = *active;
    }

    const QJsonArray guides = root.value(QStringLiteral("guides")).toArray();
    if (!guides.isEmpty() && version < 8) {
        result.error = invalidMessage();
        return result;
    }
    if (guides.size() > DocumentLimits::maxGuides) {
        result.error = tooLargeMessage();
        return result;
    }
    QSet<QUuid> guideIDs;
    for (const QJsonValue& value : guides) {
        const QJsonObject json = value.toObject();
        const auto id = parseUuid(json.value(QStringLiteral("id")));
        const QString axis = json.value(QStringLiteral("axis")).toString();
        const double position = json.value(QStringLiteral("position")).toDouble(NAN);
        if (!id || guideIDs.contains(*id) || (axis != QLatin1String("horizontal") && axis != QLatin1String("vertical")) ||
            !finite(position) || std::abs(position) > 1000000) {
            result.error = invalidMessage();
            return result;
        }
        guideIDs.insert(*id);
        doc.guides.append(Guide{*id, axis == QLatin1String("horizontal") ? Qt::Horizontal : Qt::Vertical, position});
    }

    result.document = std::move(doc);
    return result;
}

// A package as it's written: the manifest, the files in images/, and smart objects' contents as packages inside it.
struct Package {
    QByteArray manifest;
    QMap<QString, QByteArray> files;
    QList<std::pair<QString, std::shared_ptr<Package>>> packages;
};

QString encode(const Document& doc, Package& package, int depth) {
    if (depth > SmartObject::maxDepth) return tooLargeMessage();
    QJsonArray layers;
    QMap<QString, QByteArray>& files = package.files;
    QSet<QUuid> contentsWritten;
    for (const Layer& layer : doc.layers) {
        QJsonObject record = layer.extra;
        // A shape or text whose pixels were since changed some other way is saved as the pixels alone.
        // A vector layer is saved with its path beside the pixels it was drawn as, which older copies open.
        if ((layer.hasShape() || layer.hasText() || layer.extra.contains(QStringLiteral("vector"))) &&
            (layer.image.isNull() || layer.image.cacheKey() != layer.liveImageKey)) {
            record.remove(QStringLiteral("shape"));
            record.remove(QStringLiteral("text"));
            record.remove(QStringLiteral("vector"));
        }
        const QString idText = uuidString(layer.id);
        record.insert(QStringLiteral("id"), idText);
        record.insert(QStringLiteral("name"), layer.name);
        record.insert(QStringLiteral("isVisible"), layer.visible);
        record.insert(QStringLiteral("transform"), transformJson(layer.transform));
        if (layer.isGroup) record.insert(QStringLiteral("isGroup"), true);
        if (!layer.parentID.isNull()) record.insert(QStringLiteral("parentID"), uuidString(layer.parentID));
        record.insert(QStringLiteral("opacity"), layer.opacity);
        record.insert(QStringLiteral("blendMode"), blendModeName(layer.blendMode));
        if (!layer.maskSourceID.isNull()) record.insert(QStringLiteral("maskSourceID"), uuidString(layer.maskSourceID));
        if (layer.isHdr()) {
            // An HDR layer whose pixels haven't changed: its OpenEXR as it came.
            const QString name = idText + QStringLiteral(".exr");
            files.insert(name, *layer.hdr);
            record.insert(QStringLiteral("imageFile"), name);
        } else if (!layer.image.isNull()) {
            const QString name = idText + QStringLiteral(".png");
            const QByteArray data = encodePng(layer.image, false);
            if (data.isEmpty()) return QStringLiteral("An image could not be saved. The previous project has not been replaced.");
            files.insert(name, data);
            record.insert(QStringLiteral("imageFile"), name);
        }
        if (layer.mask) {
            const QString name = idText + QStringLiteral(".mask.png");
            const QByteArray data = encodePng(layer.mask->pixels, true);
            if (data.isEmpty()) return QStringLiteral("An image could not be saved. The previous project has not been replaced.");
            files.insert(name, data);
            record.insert(QStringLiteral("maskFile"), name);
            record.insert(QStringLiteral("maskEnabled"), layer.mask->enabled);
            if (layer.mask->placement) record.insert(QStringLiteral("maskPlacement"), transformJson(*layer.mask->placement));
            record.insert(QStringLiteral("maskLinked"), layer.mask->linked);
        }
        for (auto it = layer.extraFiles.begin(); it != layer.extraFiles.end(); ++it) files.insert(it.key(), it.value());
        if (layer.isSmartObject()) {
            // Instances share one copy of their contents.
            const QString folder = uuidString(layer.smart->id) + QStringLiteral(".comp");
            if (!contentsWritten.contains(layer.smart->id)) {
                auto inner = std::make_shared<Package>();
                if (const QString error = encode(*layer.smart, *inner, depth + 1); !error.isEmpty()) return error;
                package.packages.append({folder, inner});
                contentsWritten.insert(layer.smart->id);
            }
            record.insert(QStringLiteral("smartObject"), QJsonObject{{QStringLiteral("contentID"), uuidString(layer.smart->id)},
                                                                     {QStringLiteral("contents"), folder}});
        }
        layers.append(record);
    }

    QJsonObject root = doc.extra;
    root.insert(QStringLiteral("format"), kFormat);
    root.insert(QStringLiteral("version"), currentVersion);
    root.insert(QStringLiteral("colorSpace"), QStringLiteral("sRGB"));
    root.insert(QStringLiteral("documentID"), uuidString(doc.id));
    root.insert(QStringLiteral("width"), doc.width);
    root.insert(QStringLiteral("height"), doc.height);
    root.insert(QStringLiteral("resolution"), doc.resolution);
    if (!doc.activeLayerID.isNull() && doc.layer(doc.activeLayerID))
        root.insert(QStringLiteral("activeLayerID"), uuidString(doc.activeLayerID));
    root.insert(QStringLiteral("layers"), layers);
    QJsonArray guides;
    for (const Guide& guide : doc.guides)
        guides.append(QJsonObject{{QStringLiteral("id"), uuidString(guide.id)},
                                  {QStringLiteral("axis"), guide.axis == Qt::Horizontal ? QStringLiteral("horizontal") : QStringLiteral("vertical")},
                                  {QStringLiteral("position"), guide.position}});
    root.insert(QStringLiteral("guides"), guides);
    package.manifest = QJsonDocument(root).toJson(QJsonDocument::Indented);
    if (package.manifest.size() > DocumentLimits::maxManifestBytes) return tooLargeMessage();
    return {};
}

// Writes a package's files into `folder` (which exists), smart objects' contents in folders inside images/.
QString writePackage(const Package& package, const QString& folder) {
    if (!QDir().mkpath(folder + QStringLiteral("/images")))
        return QStringLiteral("The project couldn't be saved there. Check that the folder can be written to.");
    for (auto it = package.files.begin(); it != package.files.end(); ++it) {
        QSaveFile file(folder + QStringLiteral("/images/") + it.key());
        if (!file.open(QIODevice::WriteOnly) || file.write(it.value()) != it.value().size() || !file.commit())
            return QStringLiteral("An image could not be saved. The previous project has not been replaced.");
    }
    for (const auto& [name, inner] : package.packages)
        if (const QString error = writePackage(*inner, folder + QStringLiteral("/images/") + name); !error.isEmpty()) return error;
    QSaveFile manifestFile(folder + QStringLiteral("/manifest.json"));
    if (!manifestFile.open(QIODevice::WriteOnly) || manifestFile.write(package.manifest) != package.manifest.size() ||
        !manifestFile.commit())
        return QStringLiteral("The project couldn't be saved. The previous project has not been replaced.");
    return {};
}

} // namespace

LoadResult load(const QString& packagePath) {
    ContentsCache cache;
    return loadPackage(packagePath, 0, cache);
}

QString save(const Document& doc, const QString& packagePath) {
    Package package;
    if (const QString error = encode(doc, package, 0); !error.isEmpty()) return error;

    // Stage the whole package beside the destination, then swap it in.
    const QFileInfo target(packagePath);
    const QDir parent = target.absoluteDir();
    const QString stamp = QUuid::createUuid().toString(QUuid::Id128).left(8);
    const QString staging = parent.filePath(QStringLiteral(".%1.saving-%2").arg(target.fileName(), stamp));
    const QString previous = parent.filePath(QStringLiteral(".%1.old-%2").arg(target.fileName(), stamp));
    const auto fail = [&](const QString& message) {
        QDir(staging).removeRecursively();
        return message;
    };
    if (const QString error = writePackage(package, staging); !error.isEmpty()) return fail(error);

    const bool existed = target.exists();
    if (existed && !QDir().rename(target.absoluteFilePath(), previous))
        return fail(QStringLiteral("The project is open in another program, so it couldn't be replaced."));
    if (!QDir().rename(staging, target.absoluteFilePath())) {
        if (existed) QDir().rename(previous, target.absoluteFilePath());
        return fail(QStringLiteral("The project couldn't be saved. The previous project has not been replaced."));
    }
    if (existed) QDir(previous).removeRecursively();
    return {};
}

} // namespace pe::ProjectStore
