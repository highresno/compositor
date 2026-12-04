#pragma once

#include <QElapsedTimer>
#include <QImage>
#include <QObject>
#include <QString>
#include <QTimer>

#include <memory>
#include <optional>

class QAudioOutput;
class QMediaPlayer;
class QVideoFrame;
class QVideoSink;

namespace pe {

// A movie file's frames, through Qt Multimedia (MovieFramePicker.swift's AVFoundation parts): the first frame and the
// duration on import, any frame on request while scrubbing, and playback.
class MovieSource : public QObject {
    Q_OBJECT
public:
    explicit MovieSource(QObject* parent = nullptr);
    ~MovieSource() override;

    // Whether this build can read movies at all.
    static bool isAvailable();
    // Opens a movie and waits for its first frame; empty image and `error` set when it can't.
    struct Opened {
        double duration = 0;
        QImage frame;
        QString error;
    };
    static Opened open(const QString& path);

    // Starts loading `path`; frames come back through frameReady.
    void setFile(const QString& path);
    QString file() const { return path_; }
    double duration() const;
    // The frame at `seconds`, as frameReady(frame, seconds, true) once decoded; while one is coming, the newest request
    // waits its turn.
    void requestFrame(double seconds);
    void play(double from);
    void pause();
    bool isPlaying() const { return playing_; }
    double position() const;
    void setMuted(bool muted);

signals:
    // A requested frame (`requested`), or one of playback's.
    void frameReady(const QImage& frame, double seconds, bool requested);
    void playbackEnded();
    void failed(const QString& message);

private:
    void frameChanged(const QVideoFrame& frame);
    void seekNext();

    QString path_;
    QMediaPlayer* player_ = nullptr;
    QVideoSink* sink_ = nullptr;
    QAudioOutput* audio_ = nullptr;
    bool loaded_ = false;
    bool playing_ = false;
    std::optional<double> seeking_; // The request being decoded.
    std::optional<double> waiting_; // The newest request after it.
    QTimer retry_;                  // Asks for the seek again until its frame comes.
    QElapsedTimer stale_;           // Since the request; after a while any frame will do.
};

} // namespace pe
