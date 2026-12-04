#pragma once

#include "document/Document.h"

#include <QByteArray>
#include <QString>

namespace pe {

// SVG files opened as editable paths (the Vector workspace's way in): each shape a path layer with its fills,
// gradients and strokes, groups as folders, clip paths as vector masks, embedded images as pixel layers. What it
// can't keep as paths (text, filters, patterns) is drawn into pixels in its place where it has an id.
namespace SvgImport {

struct Result {
    Document document;
    int paths = 0;        // Path layers made.
    QStringList skipped;  // What was left out, for the import's note.
    QString error;        // Empty on success.
};

Result read(const QByteArray& data, const QString& name, const QString& folder = {});
Result readFile(const QString& path);

} // namespace SvgImport

} // namespace pe
