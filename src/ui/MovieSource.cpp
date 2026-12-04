#include "ui/MovieSource.h"

#include <QAudioOutput>
#include <QCoreApplication>
#include <QEventLoop>
#include <QFileInfo>
#include <QMediaPlayer>
#include <QTimer>
#include <QUrl>
#include <QVideoFrame>
#include <QVideoSink>

#include <cmath>

namespace pe {

namespace {
// The end of the track is exclusive: all the way right is its last frame.
qint64 frameTime(const QMediaPlayer* player, double seconds) {
    qint64 ms = qint64(std::llround(std::max(0.0, seconds) * 1000));
    if (player->duration() > 0) ms = std::min(ms, player->duration() - 1);
    return ms;
}
QString unreadable() { return QCoreApplication::translate("MovieSource", "The movie couldn’t be read."); }
} // namespace

MovieSource::MovieSource(QObject* parent) : QObject(parent) {
    player_ = new QMediaPlayer(this);
    sink_ = new QVideoSink(this);
    audio_ = new QAudioOutput(this);
    player_->setVideoSink(sink_);
    player_->setAudioOutput(audio_);
    connect(sink_, &QVideoSink::videoFrameChanged, this, &MovieSource::frameChanged);
    retry_.setInterval(400);
    connect(&retry_, &QTimer::timeout, this, [this] {
        if (!seeking_ || !loaded_) return retry_.stop();
        if (stale_.hasExpired(8000)) {
            retry_.stop();
            seeking_.reset();
            waiting_.reset();
            emit failed(unreadable());
            return;
        }
        player_->setPosition(frameTime(player_, *seeking_));
    });
    connect(player_, &QMediaPlayer::mediaStatusChanged, this, [this](QMediaPlayer::MediaStatus status) {
        if (status == QMediaPlayer::LoadedMedia && !loaded_) {
            loaded_ = true;
            if (!playing_) player_->pause(); // Paused, a frame shows.
            if (seeking_) player_->setPosition(frameTime(player_, *seeking_));
        } else if (status == QMediaPlayer::EndOfMedia && playing_) {
            playing_ = false;
            emit playbackEnded();
        } else if (status == QMediaPlayer::InvalidMedia) {
            emit failed(unreadable());
        }
    });
    connect(player_, &QMediaPlayer::errorOccurred, this, [this](QMediaPlayer::Error, const QString& message) {
        playing_ = false;
        seeking_.reset();
        waiting_.reset();
        emit failed(message.isEmpty() ? unreadable() : message);
    });
}

MovieSource::~MovieSource() = default;

bool MovieSource::isAvailable() { return true; }

void MovieSource::setFile(const QString& path) {
    path_ = path;
    loaded_ = false;
    playing_ = false;
    seeking_.reset();
    waiting_.reset();
    player_->setSource(QUrl::fromLocalFile(path));
}

double MovieSource::duration() const { return player_->duration() / 1000.0; }
double MovieSource::position() const { return player_->position() / 1000.0; }

void MovieSource::requestFrame(double seconds) {
    if (playing_ || player_->mediaStatus() == QMediaPlayer::EndOfMedia) pause();
    if (seeking_) {
        waiting_ = seconds;
        return;
    }
    seeking_ = seconds;
    stale_.start();
    retry_.start();
    if (loaded_) player_->setPosition(frameTime(player_, seconds));
}

void MovieSource::seekNext() {
    seeking_ = std::exchange(waiting_, std::nullopt);
    stale_.start();
    if (seeking_) retry_.start();
    else retry_.stop();
    if (seeking_ && loaded_) player_->setPosition(frameTime(player_, *seeking_));
}

void MovieSource::play(double from) {
    seeking_.reset();
    waiting_.reset();
    playing_ = true;
    player_->setPosition(frameTime(player_, from));
    player_->play();
}

void MovieSource::pause() {
    playing_ = false;
    player_->pause();
}

void MovieSource::setMuted(bool muted) { audio_->setMuted(muted); }

void MovieSource::frameChanged(const QVideoFrame& frame) {
    if (!frame.isValid()) return;
    const QImage image = frame.toImage();
    if (image.isNull()) return;
    if (seeking_) {
        const double seconds = *seeking_;
        // A frame decoded before the seek landed (the first, as the movie loads) isn't the one asked for: its span has
        // to reach the time asked for, give or take a little for decoders that stamp frames loosely.
        if (frame.startTime() >= 0) {
            const double start = frame.startTime() / 1e6;
            const double end = frame.endTime() > frame.startTime() ? frame.endTime() / 1e6 : start + 0.5;
            const double target = frameTime(player_, seconds) / 1000.0;
            if ((target < start - 0.35 || target > end + 0.35) && !stale_.hasExpired(3000)) {
                return; // retry_ asks again, as a seek made while the movie was still settling can be dropped.
            }
        }
        seekNext();
        emit frameReady(image.convertToFormat(QImage::Format_ARGB32_Premultiplied), seconds, true);
        return;
    }
    if (playing_) emit frameReady(image.convertToFormat(QImage::Format_ARGB32_Premultiplied), position(), false);
}

MovieSource::Opened MovieSource::open(const QString& path) {
    Opened result;
    if (!QFileInfo::exists(path)) {
        result.error = unreadable();
        return result;
    }
    MovieSource source;
    source.setMuted(true);
    QEventLoop loop;
    connect(&source, &MovieSource::frameReady, &loop, [&](const QImage& frame, double, bool) {
        result.frame = frame;
        loop.quit();
    });
    connect(&source, &MovieSource::failed, &loop, [&](const QString& message) {
        result.error = message;
        loop.quit();
    });
    QTimer::singleShot(20000, &loop, [&] {
        result.error = unreadable();
        loop.quit();
    });
    source.setFile(path);
    source.requestFrame(0);
    loop.exec();
    result.duration = source.duration();
    if (!result.frame.isNull() && result.duration <= 0) result.error = unreadable();
    if (!result.error.isEmpty()) result.frame = {};
    return result;
}

} // namespace pe
