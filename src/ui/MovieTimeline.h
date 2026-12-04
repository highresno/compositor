#pragma once

#include <QImage>
#include <QPointer>
#include <QUuid>
#include <QWidget>

#include <functional>
#include <optional>

class QLabel;
class QSlider;
class QToolButton;

namespace pe {

class EditorSession;
class MovieSource;

// A movie layer's timeline under the canvas (MovieFramePicker.swift, MovieTimeline): play and pause, mute, a playhead to
// scrub and the time. Scrubbing and playing show frames on the canvas; letting go picks the frame there as the layer's
// pixels, one undo step. Right-click: Grab Frame (a still layer above) and Relink… for a movie that moved. Shown only
// while the active layer is a movie layer.
class MovieTimeline : public QWidget {
    Q_OBJECT
public:
    explicit MovieTimeline(EditorSession* session, QWidget* parent = nullptr);

    bool isPlaying() const;
    void setPlaying(bool on);
    // Picks the frame at `seconds`, as letting go of the playhead there does.
    void seek(double seconds);
    void grab();
    void relink();
    // Lets go of the movie file (Windows keeps an open file from being moved or deleted); it's opened again as needed.
    // Done whenever no movie layer is active.
    void release();
    // For tests: answers Relink…'s file dialog.
    std::function<QString()> relinkPathHook;
    QSlider* slider() const { return slider_; }
    QString failure() const;
    static constexpr const char* mutedKey = "moviePlaybackMuted";

protected:
    void contextMenuEvent(QContextMenuEvent* event) override;

private:
    void refresh();
    MovieSource* source();
    void frameReady(const QImage& frame, double seconds, bool requested);
    void fail(const QString& message);
    void showTime(double seconds);

    EditorSession* session_;
    QPointer<MovieSource> source_;
    QUuid layerID_;
    QToolButton* play_ = nullptr;
    QToolButton* mute_ = nullptr;
    QSlider* slider_ = nullptr;
    QLabel* time_ = nullptr;
    QLabel* failure_ = nullptr;
    bool dragging_ = false;
    bool syncing_ = false;
    bool muted_ = false;
    QImage lastFrame_; // Playback's latest, which pausing keeps.
    double lastSeconds_ = 0;
    std::optional<double> committing_; // A frame asked for to become the layer's.
};

} // namespace pe
