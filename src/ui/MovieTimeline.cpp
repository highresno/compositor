#include "ui/MovieTimeline.h"

#include "document/EditorSession.h"
#include "document/Movie.h"
#include "icons/IconProvider.h"
#include "theme/Theme.h"
#include "ui/MovieSource.h"

#include <QContextMenuEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QSettings>
#include <QSlider>
#include <QToolButton>
#include <QVBoxLayout>

#include <cmath>

namespace pe {

namespace {
int token(const char* key) { return Theme::size(QString::fromLatin1(key)); }
QString unavailable(bool playing) {
    return playing ? QObject::tr("Movie unavailable. Right-click the timeline to relink and play.")
                   : QObject::tr("Movie unavailable. Right-click the timeline to relink and scrub.");
}
} // namespace

MovieTimeline::MovieTimeline(EditorSession* session, QWidget* parent) : QWidget(parent), session_(session) {
    setObjectName(QStringLiteral("MovieTimeline"));
    setAttribute(Qt::WA_StyledBackground);
    auto* column = new QVBoxLayout(this);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);
    auto* line = new QFrame(this);
    line->setObjectName(QStringLiteral("Divider"));
    line->setFixedHeight(Theme::size(QStringLiteral("size.divider")));
    column->addWidget(line);
    failure_ = new QLabel(this);
    failure_->setObjectName(QStringLiteral("ToolHeaderNote"));
    failure_->setContentsMargins(token("size.gif.barPaddingX"), 0, token("size.gif.barPaddingX"), 0);
    failure_->hide();
    column->addWidget(failure_);
    auto* bar = new QWidget(this);
    bar->setFixedHeight(token("size.layersPanel.footerHeight"));
    auto* row = new QHBoxLayout(bar);
    row->setContentsMargins(token("size.gif.barPaddingX"), 0, token("size.gif.barPaddingX"), 0);
    row->setSpacing(token("size.gif.spacing"));
    play_ = new QToolButton(bar);
    play_->setObjectName(QStringLiteral("MoviePlay"));
    play_->setAutoRaise(true);
    play_->setFocusPolicy(Qt::NoFocus);
    connect(play_, &QToolButton::clicked, this, [this] { setPlaying(!isPlaying()); });
    mute_ = new QToolButton(bar);
    mute_->setObjectName(QStringLiteral("MovieMute"));
    mute_->setAutoRaise(true);
    mute_->setFocusPolicy(Qt::NoFocus);
    muted_ = QSettings().value(QString::fromLatin1(mutedKey), false).toBool();
    connect(mute_, &QToolButton::clicked, this, [this] {
        muted_ = !muted_;
        QSettings().setValue(QString::fromLatin1(mutedKey), muted_);
        if (source_) source_->setMuted(muted_);
        refresh();
    });
    slider_ = new QSlider(Qt::Horizontal, bar);
    slider_->setObjectName(QStringLiteral("MoviePlayhead"));
    slider_->setAccessibleName(tr("Movie playhead"));
    connect(slider_, &QSlider::sliderPressed, this, [this] {
        dragging_ = true;
        if (isPlaying()) setPlaying(false);
    });
    connect(slider_, &QSlider::sliderReleased, this, [this] {
        dragging_ = false;
        seek(slider_->value() / 1000.0);
    });
    connect(slider_, &QSlider::valueChanged, this, [this](int value) {
        if (syncing_) return;
        showTime(value / 1000.0);
        if (!dragging_) return seek(value / 1000.0);
        // Scrubbing: the frame there shows on the canvas, not yet chosen.
        if (MovieSource* movie = source()) movie->requestFrame(value / 1000.0);
    });
    time_ = new QLabel(bar);
    time_->setObjectName(QStringLiteral("MovieTime"));
    time_->setMinimumWidth(time_->fontMetrics().horizontalAdvance(QStringLiteral("00:00.00")));
    row->addWidget(play_);
    row->addWidget(mute_);
    row->addWidget(slider_, 1);
    row->addWidget(time_);
    column->addWidget(bar);

    for (auto signal : {&EditorSession::activeLayerChanged, &EditorSession::documentChanged})
        connect(session_, signal, this, &MovieTimeline::refresh);
    connect(&Theme::instance(), &Theme::changed, this, &MovieTimeline::refresh);
    refresh();
}

void MovieTimeline::release() {
    if (!source_) return;
    source_->pause();
    source_->deleteLater();
    source_ = nullptr;
}

bool MovieTimeline::isPlaying() const { return source_ && source_->isPlaying(); }

QString MovieTimeline::failure() const { return failure_->isVisible() ? failure_->text() : QString(); }

MovieSource* MovieTimeline::source() {
    const Layer* layer = session_->movieLayer();
    const auto link = layer ? Movie::link(*layer) : std::nullopt;
    const QString path = link ? link->path() : QString();
    if (path.isEmpty() || !QFileInfo::exists(path)) {
        fail(unavailable(false));
        return nullptr;
    }
    if (!source_ || source_->file() != path) {
        delete source_;
        source_ = new MovieSource(this);
        source_->setMuted(muted_);
        connect(source_, &MovieSource::frameReady, this, &MovieTimeline::frameReady);
        connect(source_, &MovieSource::failed, this, [this](const QString&) { fail(unavailable(false)); });
        connect(source_, &MovieSource::playbackEnded, this, [this] {
            // At the end: its last frame is chosen.
            if (const Layer* movie = session_->movieLayer())
                if (const auto link = Movie::link(*movie)) {
                    if (!lastFrame_.isNull()) session_->selectMovieFrame(layerID_, std::exchange(lastFrame_, QImage()), link->duration);
                    else seek(link->duration);
                }
            refresh();
        });
        source_->setFile(path);
    }
    return source_;
}

void MovieTimeline::fail(const QString& message) {
    committing_.reset();
    session_->clearMoviePreview();
    failure_->setText(message);
    failure_->show();
}

void MovieTimeline::showTime(double seconds) { time_->setText(Movie::timeText(seconds)); }

void MovieTimeline::setPlaying(bool on) {
    const Layer* layer = session_->movieLayer();
    const auto link = layer ? Movie::link(*layer) : std::nullopt;
    if (!link) return;
    if (!on) {
        if (!isPlaying()) return;
        // Paused: the frame showing becomes the layer's.
        source_->pause();
        if (!lastFrame_.isNull()) session_->selectMovieFrame(layerID_, std::exchange(lastFrame_, QImage()), std::clamp(lastSeconds_, 0.0, link->duration));
        else seek(std::clamp(source_->position(), 0.0, link->duration));
        refresh();
        return;
    }
    MovieSource* movie = source();
    if (!movie) {
        fail(unavailable(true));
        return;
    }
    failure_->hide();
    const double from = slider_->value() / 1000.0 >= link->duration - 0.001 ? 0 : slider_->value() / 1000.0;
    lastFrame_ = {};
    movie->play(from);
    refresh();
}

void MovieTimeline::seek(double seconds) {
    const Layer* layer = session_->movieLayer();
    if (!layer || !Movie::link(*layer)) return;
    MovieSource* movie = source();
    if (!movie) return;
    failure_->hide();
    committing_ = seconds;
    movie->requestFrame(seconds);
}

void MovieTimeline::frameReady(const QImage& frame, double seconds, bool requested) {
    if (layerID_.isNull()) return;
    if (!requested) {
        // Playing: the frame shows, and the playhead follows.
        lastFrame_ = frame;
        lastSeconds_ = seconds;
        session_->setMoviePreview(layerID_, frame);
        syncing_ = true;
        slider_->setValue(int(std::lround(seconds * 1000)));
        syncing_ = false;
        showTime(seconds);
        return;
    }
    if (committing_ && std::abs(*committing_ - seconds) < 1e-6 && !dragging_) {
        committing_.reset();
        session_->selectMovieFrame(layerID_, frame, seconds);
        return;
    }
    session_->setMoviePreview(layerID_, frame);
}

void MovieTimeline::grab() {
    if (const Layer* layer = session_->movieLayer()) session_->grabMovieFrame(layer->id);
}

void MovieTimeline::relink() {
    const Layer* layer = session_->movieLayer();
    if (!layer) return;
    if (isPlaying()) source_->pause();
    const QUuid id = layer->id;
    const QString path = relinkPathHook ? relinkPathHook()
                                        : QFileDialog::getOpenFileName(this, tr("Relink Movie"), QString(),
                                                                       tr("Movies (%1)").arg(Movie::filePatterns().join(u' ')));
    if (path.isEmpty()) return;
    const MovieSource::Opened opened = MovieSource::open(path);
    if (!opened.error.isEmpty()) {
        fail(opened.error);
        return;
    }
    failure_->hide();
    delete source_;
    session_->relinkMovie(id, MovieLink::forFile(path, opened.duration), opened.frame);
}

void MovieTimeline::contextMenuEvent(QContextMenuEvent* event) {
    QMenu menu(this);
    QAction* grabAction = menu.addAction(tr("Grab Frame"), this, &MovieTimeline::grab);
    grabAction->setEnabled(!isPlaying() && !committing_ && session_->canEditLayers());
    menu.addAction(tr("Relink…"), this, &MovieTimeline::relink);
    menu.exec(event->globalPos());
}

void MovieTimeline::refresh() {
    const Layer* layer = session_->movieLayer();
    const auto link = layer ? Movie::link(*layer) : std::nullopt;
    setVisible(link.has_value());
    if (!link) {
        release();
        if (!layerID_.isNull()) session_->clearMoviePreview();
        layerID_ = {};
        committing_.reset();
        return;
    }
    if (layer->id != layerID_) {
        if (source_) source_->pause();
        if (!layerID_.isNull()) session_->clearMoviePreview();
        layerID_ = layer->id;
        failure_->hide();
        committing_.reset();
    }
    play_->setIcon(Icons::get(isPlaying() ? Icon::Pause : Icon::Play));
    play_->setToolTip(isPlaying() ? tr("Pause") : tr("Play"));
    mute_->setIcon(Icons::get(muted_ ? Icon::Muted : Icon::Sound));
    mute_->setToolTip(muted_ ? tr("Unmute movie") : tr("Mute movie"));
    if (!dragging_ && !isPlaying()) {
        syncing_ = true;
        slider_->setRange(0, int(std::lround(link->duration * 1000)));
        slider_->setValue(int(std::lround(link->seconds * 1000)));
        syncing_ = false;
        showTime(link->seconds);
    }
}

} // namespace pe
