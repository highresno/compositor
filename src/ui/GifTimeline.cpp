#include "ui/GifTimeline.h"

#include "document/EditorSession.h"
#include "document/Gif.h"
#include "icons/IconProvider.h"
#include "theme/Theme.h"

#include <QActionGroup>
#include <QContextMenuEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScrollArea>
#include <QSlider>
#include <QToolButton>
#include <QVBoxLayout>

namespace pe {

namespace {
int token(const char* key) { return Theme::size(QString::fromLatin1(key)); }
} // namespace

// The thumbnails, painted in a row; a click picks a frame, right-click offers Duplicate and Delete.
class GifStrip : public QWidget {
public:
    explicit GifStrip(GifTimeline* timeline) : QWidget(timeline), timeline_(timeline) {}

    QSize sizeHint() const override {
        const int count = frames().size();
        return QSize(token("size.gif.paddingX") * 2 + count * token("size.gif.thumb") + std::max(0, count - 1) * token("size.gif.spacing"),
                     token("size.gif.stripHeight"));
    }
    QSize minimumSizeHint() const override { return sizeHint(); }

    QList<Gif::Frame> frames() const {
        const Layer* layer = timeline_->session_->gifLayer();
        return layer ? Gif::frames(*layer) : QList<Gif::Frame>();
    }

    int positionAt(const QPoint& point) const {
        const QList<Gif::Frame> all = frames();
        for (int i = 0; i < all.size(); ++i)
            if (timeline_->thumbnailRect(i).adjusted(0, 0, 0, token("size.gif.numberGap") * 4).contains(point)) return i;
        return -1;
    }

protected:
    void paintEvent(QPaintEvent* event) override {
        const Layer* layer = timeline_->session_->gifLayer();
        if (!layer) return;
        QPainter painter(this);
        painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        const QList<Gif::Frame> all = Gif::frames(*layer);
        const int selected = Gif::selectedFrame(*layer);
        const int radius = token("size.gif.radius");
        painter.setFont(Theme::font(FontRole::Caption));
        for (int i = 0; i < all.size(); ++i) {
            const QRect box = timeline_->thumbnailRect(i);
            if (!box.intersects(event->rect().adjusted(-box.width(), 0, box.width(), 0))) continue;
            const bool chosen = all[i].index == selected;
            QPainterPath shape;
            shape.addRoundedRect(QRectF(box), radius, radius);
            painter.fillPath(shape, Theme::color(QStringLiteral("color.gif.thumbBack")));
            const QImage image = timeline_->thumbnail(all[i].index);
            if (!image.isNull()) {
                const QSize fitted = image.size().scaled(box.size(), Qt::KeepAspectRatio);
                const QRect target(box.center() - QPoint(fitted.width() / 2, fitted.height() / 2), fitted);
                painter.save();
                painter.setClipPath(shape);
                painter.drawImage(target, image);
                painter.restore();
            }
            painter.setBrush(Qt::NoBrush);
            painter.setPen(chosen ? QPen(Theme::color(QStringLiteral("color.accent")), 2)
                                  : QPen(Theme::color(QStringLiteral("color.gif.thumbEdge")), 1));
            painter.drawRoundedRect(QRectF(box).adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
            painter.setPen(Theme::color(chosen ? QStringLiteral("color.ink") : QStringLiteral("color.ink.muted")));
            const QRect number(box.left(), box.bottom() + token("size.gif.numberGap"), box.width(), painter.fontMetrics().height());
            painter.drawText(number, Qt::AlignHCenter | Qt::AlignTop, QString::number(i + 1));
        }
    }

    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() != Qt::LeftButton) return;
        if (const int position = positionAt(event->position().toPoint()); position >= 0) timeline_->showFrameAt(position);
    }

    void contextMenuEvent(QContextMenuEvent* event) override {
        if (const int position = positionAt(event->pos()); position >= 0) timeline_->frameMenu(position, event->globalPos());
    }

private:
    GifTimeline* timeline_;
};

GifTimeline::GifTimeline(EditorSession* session, QWidget* parent) : QWidget(parent), session_(session) {
    setObjectName(QStringLiteral("GifTimeline"));
    setAttribute(Qt::WA_StyledBackground);
    auto* column = new QVBoxLayout(this);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);

    strip_ = new GifStrip(this);
    scroller_ = new QScrollArea(this);
    scroller_->setObjectName(QStringLiteral("GifStripScroller"));
    scroller_->setFrameShape(QFrame::NoFrame);
    scroller_->setWidget(strip_);
    scroller_->setWidgetResizable(false);
    scroller_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroller_->setFixedHeight(token("size.gif.stripHeight"));
    column->addWidget(scroller_);

    auto* line = new QFrame(this);
    line->setObjectName(QStringLiteral("Divider"));
    line->setFixedHeight(Theme::size(QStringLiteral("size.divider")));
    column->addWidget(line);

    auto* bar = new QWidget(this);
    bar->setFixedHeight(token("size.layersPanel.footerHeight"));
    auto* row = new QHBoxLayout(bar);
    row->setContentsMargins(token("size.gif.barPaddingX"), 0, token("size.gif.barPaddingX"), 0);
    row->setSpacing(token("size.gif.spacing"));
    play_ = new QToolButton(bar);
    play_->setObjectName(QStringLiteral("GifPlay"));
    play_->setAutoRaise(true);
    play_->setFocusPolicy(Qt::NoFocus);
    connect(play_, &QToolButton::clicked, this, [this] { setPlaying(!playing_); });
    delay_ = new QToolButton(bar);
    delay_->setObjectName(QStringLiteral("GifDelay"));
    delay_->setPopupMode(QToolButton::InstantPopup);
    delay_->setToolTip(tr("How long each frame shows"));
    auto* menu = new QMenu(delay_);
    connect(menu, &QMenu::aboutToShow, this, [this, menu] {
        menu->clear();
        const Layer* layer = session_->gifLayer();
        if (!layer) return;
        auto* group = new QActionGroup(menu);
        const bool uniform = Gif::uniformTiming(*layer);
        const int every = int(std::lround(Gif::uniformDelay(*layer) * 1000));
        QAction* original = menu->addAction(tr("%1 · Original").arg(delay_->property("original").toString()));
        original->setCheckable(true);
        original->setChecked(!uniform);
        group->addAction(original);
        connect(original, &QAction::triggered, this, [this] { session_->setGifTiming(false, 0); });
        menu->addSeparator();
        for (int milliseconds : {20, 33, 40, 50, 67, 80, 100, 125, 150, 200, 250, 500, 1000}) {
            const double fps = 1000.0 / milliseconds;
            QAction* action = menu->addAction(tr("%1 ms · %2 fps").arg(milliseconds).arg(QLocale().toString(fps, 'g', fps < 10 ? 2 : 3)));
            action->setCheckable(true);
            action->setChecked(uniform && every == milliseconds);
            group->addAction(action);
            connect(action, &QAction::triggered, this, [this, milliseconds] { session_->setGifTiming(true, milliseconds / 1000.0); });
        }
    });
    delay_->setMenu(menu);
    slider_ = new QSlider(Qt::Horizontal, bar);
    slider_->setObjectName(QStringLiteral("GifFrameSlider"));
    slider_->setFixedWidth(token("size.gif.sliderWidth"));
    connect(slider_, &QSlider::valueChanged, this, [this](int value) {
        if (!syncing_) showFrameAt(value - 1);
    });
    counter_ = new QLabel(bar);
    counter_->setObjectName(QStringLiteral("GifFrameCounter"));
    counter_->setMinimumWidth(counter_->fontMetrics().horizontalAdvance(QStringLiteral("0000 / 0000")));
    row->addWidget(play_);
    row->addWidget(delay_);
    row->addWidget(slider_);
    row->addWidget(counter_);
    row->addStretch(1);
    column->addWidget(bar);

    timer_.setSingleShot(true);
    connect(&timer_, &QTimer::timeout, this, &GifTimeline::step);
    for (auto signal : {&EditorSession::gifChanged, &EditorSession::activeLayerChanged, &EditorSession::documentChanged})
        connect(session_, signal, this, &GifTimeline::refresh);
    connect(&Theme::instance(), &Theme::changed, this, &GifTimeline::refresh);
    refresh();
}

QRect GifTimeline::thumbnailRect(int position) const {
    const int side = token("size.gif.thumb");
    return QRect(token("size.gif.paddingX") + position * (side + token("size.gif.spacing")), token("size.gif.paddingTop"), side, side);
}

QImage GifTimeline::thumbnail(int index) {
    const Layer* layer = session_->gifLayer();
    if (!layer) return {};
    // The frame showing is the layer's own image, painted or not; the others come from the GIF.
    const bool shown = Gif::selectedFrame(*layer) == index;
    const qint64 key = shown ? layer->image.cacheKey() : 0;
    const auto found = thumbnails_.constFind(index);
    if (found != thumbnails_.constEnd() && found->first == key) return found->second;
    const int side = token("size.gif.thumb") * 2;
    const QImage image = shown ? layer->image.scaled(side, side, Qt::KeepAspectRatio, Qt::SmoothTransformation)
                               : Gif::thumbnail(*layer, index, side);
    thumbnails_.insert(index, {key, image});
    return image;
}

void GifTimeline::refresh() {
    const Layer* layer = session_->gifLayer();
    setVisible(layer != nullptr);
    if (!layer) {
        setPlaying(false);
        layerID_ = QUuid();
        thumbnails_.clear();
        return;
    }
    if (layer->id != layerID_) {
        layerID_ = layer->id;
        thumbnails_.clear();
        setPlaying(false);
    }
    const QList<Gif::Frame> all = Gif::frames(*layer);
    const int selected = Gif::selectedFrame(*layer);
    int position = 0;
    for (int i = 0; i < all.size(); ++i)
        if (all[i].index == selected) position = i;
    syncing_ = true;
    slider_->setRange(1, std::max(1, int(all.size())));
    slider_->setValue(position + 1);
    slider_->setEnabled(all.size() > 1);
    syncing_ = false;
    counter_->setText(QStringLiteral("%1 / %2").arg(position + 1, 2, 10, QLatin1Char('0')).arg(all.size(), 2, 10, QLatin1Char('0')));
    // The GIF's own delays: one, or the shortest to the longest when its frames differ.
    int shortest = INT_MAX, longest = 0;
    for (const Gif::Frame& frame : all) {
        const int ms = int(std::lround(frame.ownDelay * 1000));
        shortest = std::min(shortest, ms), longest = std::max(longest, ms);
    }
    const QString original = all.isEmpty() ? QString()
                             : shortest == longest ? tr("%1 ms").arg(shortest)
                                                   : tr("%1–%2 ms").arg(shortest).arg(longest);
    delay_->setProperty("original", original);
    delay_->setText(Gif::uniformTiming(*layer) ? tr("%1 ms").arg(std::lround(Gif::uniformDelay(*layer) * 1000)) : original);
    play_->setIcon(Icons::get(playing_ ? Icon::Pause : Icon::Play));
    play_->setToolTip(playing_ ? tr("Pause") : tr("Play"));
    play_->setEnabled(all.size() > 1);
    strip_->resize(strip_->sizeHint());
    strip_->update();
    scroller_->ensureVisible(thumbnailRect(position).center().x(), 0, thumbnailRect(0).width(), 0);
}

void GifTimeline::setPlaying(bool on) {
    const Layer* layer = session_->gifLayer();
    on = on && layer && Gif::frames(*layer).size() > 1;
    if (on == playing_) return;
    playing_ = on;
    if (on) {
        for (const Gif::Frame& frame : Gif::frames(*layer))
            if (frame.index == Gif::selectedFrame(*layer)) timer_.start(int(std::lround(std::max(Gif::minimumDelay, frame.delay) * 1000)));
    } else {
        timer_.stop();
    }
    play_->setIcon(Icons::get(playing_ ? Icon::Pause : Icon::Play));
    play_->setToolTip(playing_ ? tr("Pause") : tr("Play"));
}

void GifTimeline::step() {
    const Layer* layer = session_->gifLayer();
    if (!playing_ || !layer) return setPlaying(false);
    const QList<Gif::Frame> all = Gif::frames(*layer);
    int position = 0;
    for (int i = 0; i < all.size(); ++i)
        if (all[i].index == Gif::selectedFrame(*layer)) position = i;
    const Gif::Frame next = all.value((position + 1) % std::max<qsizetype>(1, all.size()));
    session_->selectGifFrame(next.index);
    timer_.start(int(std::lround(std::max(Gif::minimumDelay, next.delay) * 1000)));
}

void GifTimeline::showFrameAt(int position) {
    const Layer* layer = session_->gifLayer();
    if (!layer) return;
    setPlaying(false);
    const QList<Gif::Frame> all = Gif::frames(*layer);
    if (position >= 0 && position < all.size()) session_->selectGifFrame(all[position].index);
}

void GifTimeline::frameMenu(int position, const QPoint& global) {
    const Layer* layer = session_->gifLayer();
    if (!layer) return;
    const QList<Gif::Frame> all = Gif::frames(*layer);
    if (position < 0 || position >= all.size()) return;
    const int index = all[position].index;
    setPlaying(false);
    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    QAction* duplicate = menu->addAction(tr("Duplicate Frame"));
    duplicate->setEnabled(all.size() < Gif::maxFrames);
    connect(duplicate, &QAction::triggered, this, [this, index] { session_->duplicateGifFrame(index); });
    QAction* remove = menu->addAction(tr("Delete Frame"));
    remove->setEnabled(all.size() > 1);
    connect(remove, &QAction::triggered, this, [this, index] { session_->deleteGifFrame(index); });
    menu->popup(global);
}

} // namespace pe
