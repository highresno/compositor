#pragma once

#include "document/Document.h"

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <functional>

namespace pe {

// PDF and Illustrator (.ai, its PDF part) files opened as editable paths, as Illustrator and Affinity open them:
// each filled or stroked path a path layer (solid colors, axial and radial shadings as gradients, strokes with their
// caps, joins and dashes, opacity), clipping paths as vector masks, Illustrator's layers (optional content) as
// folders, images as pixel layers. A page is the canvas; several pages sit side by side, each an artboard. Text
// isn't read as paths: the page drawn as pixels is kept as a hidden layer under it instead, as the note says.
namespace PdfImport {

struct Result {
    Document document;
    int paths = 0;        // Path layers made.
    int pages = 0;
    QStringList skipped;  // What was left out or changed, for the import's note.
    QString error;        // Empty on success.
};

// `pageImage` draws a page (0-based) at a size, for the hidden pixel layer behind text; none leaves it out.
using PageRenderer = std::function<QImage(int page, QSize size)>;

Result read(const QByteArray& data, const QString& name, const PageRenderer& pageImage = {});
Result readFile(const QString& path);
// A PDF file, or an Illustrator file with a PDF part.
bool matches(const QString& path);

} // namespace PdfImport

} // namespace pe
