#pragma once

#include "document/Document.h"

#include <QByteArray>
#include <QString>

#include <optional>

namespace pe {

// A movie layer's link to its file (MovieFramePicker.swift, MovieLink): the layer's pixels are the chosen frame, and the
// link lets the timeline under the canvas scrub, play and pick another. Kept in the manifest as the original keeps it:
// `movie` with a bookmark, the duration and the playhead in seconds. The original's bookmark is a macOS sandbox
// bookmark; this app's names the file's path, and a link it can't follow asks to be relinked.
struct MovieLink {
    QByteArray bookmark;
    double duration = 0;
    double seconds = 0;

    static MovieLink forFile(const QString& path, double duration, double seconds = 0);
    // The movie's file; empty when the bookmark isn't one this app can follow.
    QString path() const;
    friend bool operator==(const MovieLink&, const MovieLink&) = default;
};

namespace Movie {
std::optional<MovieLink> link(const Layer& layer);
void setLink(Layer& layer, const std::optional<MovieLink>& link);
// MPEG-4 and QuickTime movies, as the original takes.
bool matches(const QString& path);
QStringList filePatterns();
// "0:01.50", as the timeline shows the playhead.
QString timeText(double seconds);
} // namespace Movie

} // namespace pe
