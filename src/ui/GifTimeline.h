#pragma once

#include <QHash>
#include <QImage>
#include <QList>
#include <QTimer>
#include <QUuid>
#include <QWidget>

class QLabel;
class QScrollArea;
class QSlider;
class QToolButton;

namespace pe {

class EditorSession;

// A GIF layer's frames under the canvas (GIFTimeline.swift): a strip of thumbnails, play and pause, one delay for every
// frame or each its own, and a slider through the frames. A click shows a frame, which painting and filters then
// change; right-click duplicates or deletes it. Shown only while the active layer is a GIF layer.
class GifTimeline : public QWidget {
    Q_OBJECT
public:
    explicit GifTimeline(EditorSession* session, QWidget* parent = nullptr);

    bool isPlaying() const { return playing_; }
    void setPlaying(bool on);
    // For tests: the frame strip's widget, whose clicks pick frames.
    QWidget* strip() const { return strip_; }
    QRect thumbnailRect(int position) const;

private:
    void refresh();
    void step();
    void showFrameAt(int position);
    void frameMenu(int position, const QPoint& global);
    QImage thumbnail(int index);

    EditorSession* session_;
    QWidget* strip_ = nullptr;
    QScrollArea* scroller_ = nullptr;
    QToolButton* play_ = nullptr;
    QToolButton* delay_ = nullptr;
    QSlider* slider_ = nullptr;
    QLabel* counter_ = nullptr;
    QTimer timer_;
    bool playing_ = false;
    bool syncing_ = false;
    QUuid layerID_;
    QHash<int, std::pair<qint64, QImage>> thumbnails_; // By frame identity: the image it was made from, and it.

    friend class GifStrip;
};

} // namespace pe
