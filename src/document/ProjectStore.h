#pragma once

#include "document/Document.h"

#include <QMap>
#include <QSet>
#include <QString>

#include <functional>

namespace pe {

// Reads and writes `.comp` projects: a folder holding manifest.json and images/<layer UUID>.png (and .mask.png),
// the same format the macOS app uses (ProjectStore.swift, docs/project-format.md), so a project opens on both.
namespace ProjectStore {

constexpr int currentVersion = 23;

struct LoadResult {
    std::optional<Document> document;
    QString error; // Shown to the person when document is empty.
};

LoadResult load(const QString& packagePath);

// A project as it's written: manifest.json and the files under images/, by name.
struct Package {
    QByteArray manifest;
    QMap<QString, QByteArray> files;
    QMap<QString, qint64> imageKeys; // Each layer image's and mask's file name and the QImage::cacheKey it came from.
    QSet<QString> skipped;           // Names left out of files because alreadyStored said the caller holds them.
};
// Builds the package without writing anything; safe on a worker thread with a copy of the document. Images whose
// cacheKey alreadyStored answers true for are named in the manifest but not encoded. An error message, or empty.
QString encode(const Document& document, Package& package, const std::function<bool(qint64 imageKey)>& alreadyStored = {});
// Writes the whole package next to the destination and swaps it in only once complete, so a failed save never
// damages the previous project. Returns an error message, or an empty string on success.
QString save(const Document& document, const QString& packagePath);

// The UUID spelling the format uses: uppercase, no braces.
QString uuidString(const QUuid& id);

} // namespace ProjectStore
} // namespace pe
