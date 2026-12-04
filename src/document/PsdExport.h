#pragma once

#include "document/Document.h"

#include <QByteArray>
#include <QImage>
#include <QString>

namespace pe::PsdExport {

// Export As › PSD (PSDWriter.swift, from Compositor, MIT; Adobe's Photoshop File Formats Specification): the layers,
// for people on Photoshop or After Effects. Pixel layers keep their names, places, opacity, visibility, blend modes and
// masks; folders become groups and clipping stacks stay clipped. Text, shapes and effects go out as the pixels they
// draw; adjustment layers are left out. A flattened copy goes in too, for apps that don't read layers. With a 16-bit
// layer in the document, the whole file is 16 bits a channel.

// What won't go into the file as it is here, as a line or two for Export As; empty when nothing changes.
QString summary(const Document& document);

struct Result {
    QByteArray data;
    QImage preview; // The flattened document, 8-bit.
    QString error;
};
Result write(const Document& document);

} // namespace pe::PsdExport
