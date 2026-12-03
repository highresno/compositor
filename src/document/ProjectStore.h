#pragma once

#include "document/Document.h"

#include <QString>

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
// Writes the whole package next to the destination and swaps it in only once complete, so a failed save never
// damages the previous project. Returns an error message, or an empty string on success.
QString save(const Document& document, const QString& packagePath);

// The UUID spelling the format uses: uppercase, no braces.
QString uuidString(const QUuid& id);

} // namespace ProjectStore
} // namespace pe
