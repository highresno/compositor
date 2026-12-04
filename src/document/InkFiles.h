#pragma once

#include "document/Cmyk.h"

#include <QByteArray>

namespace pe::InkFiles {

// Export As in CMYK (ImageExporter.swift's CMYK paths): the inks Cmyk::convert gives, written with the profile they're
// for embedded, so print shops and Photoshop read them as made.

// Baseline JPEG, four components with Adobe's marker (inverted, as Photoshop writes CMYK) and the profile in APP2.
QByteArray jpeg(const Cmyk::InkImage& ink, double quality, const QByteArray& icc);
// TIFF, separated (CMYK), deflated with horizontal differencing, the profile in its ICC tag, at `resolution`.
QByteArray tiff(const Cmyk::InkImage& ink, const QByteArray& icc, double resolution);
// A one-page PDF at `resolution`, the picture an ICC-based CMYK image.
QByteArray pdf(const Cmyk::InkImage& ink, const QByteArray& icc, double resolution);

} // namespace pe::InkFiles
