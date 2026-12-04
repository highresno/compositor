#include "ui/AdjustmentControls.h"

#include "icons/IconProvider.h"
#include "theme/Theme.h"
#include "ui/Controls.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QLinearGradient>
#include <QLocale>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <cmath>

namespace pe {

namespace {

int token(const char* key) { return Theme::size(QString::fromLatin1(key)); }
QColor color(const char* key) { return Theme::color(QString::fromLatin1(key)); }

// Up to `decimals` places, without trailing zeros.
QString formatted(double value, int decimals) {
    QString text = QLocale::c().toString(value, 'f', decimals);
    if (decimals > 0 && text.contains(QLatin1Char('.'))) {
        while (text.endsWith(QLatin1Char('0'))) text.chop(1);
        if (text.endsWith(QLatin1Char('.'))) text.chop(1);
    }
    return text == QStringLiteral("-0") ? QStringLiteral("0") : text;
}

QColor hsb(double degrees, double saturation, double brightness) {
    double turns = degrees / 360;
    turns -= std::floor(turns);
    return QColor::fromHsvF(float(turns), float(saturation), float(brightness));
}

// Below the graph: a triangle pointing up at `x`, filled, with an outline in Light for the white one.
void paintHandle(QPainter& painter, double x, double top, const QColor& fill, bool outlined) {
    const double size = token("size.adjust.handleSize");
    // Kept whole at the ends of the range.
    const double width = painter.device()->width() / painter.device()->devicePixelRatioF();
    x = std::min(width - size / 2, std::max(size / 2, x));
    QPainterPath triangle;
    triangle.moveTo(x, top + 3);
    triangle.lineTo(x + size / 2, top + 3 + size * 0.85);
    triangle.lineTo(x - size / 2, top + 3 + size * 0.85);
    triangle.closeSubpath();
    painter.setPen(Qt::NoPen);
    painter.setBrush(Theme::color(QStringLiteral("color.control.markerFill")));
    painter.drawPath(triangle.translated(0, 0.5));
    painter.setBrush(fill);
    painter.drawPath(triangle);
    if (outlined && color("color.adjust.handleOutline").alpha() > 0) {
        painter.setPen(QPen(color("color.adjust.handleOutline"), 1));
        painter.setBrush(Qt::NoBrush);
        painter.drawPath(triangle);
    }
}

QColor channelColor(LevelsChannel channel, bool curve) {
    switch (channel) {
    case LevelsChannel::RGB: return curve ? color("color.adjust.curveRGB") : color("color.adjust.histogram");
    case LevelsChannel::Red: return curve ? color("color.adjust.curveRed") : color("color.adjust.red");
    case LevelsChannel::Green: return curve ? color("color.adjust.curveGreen") : color("color.adjust.green");
    case LevelsChannel::Blue: return curve ? color("color.adjust.curveBlue") : color("color.adjust.blue");
    }
    return {};
}

} // namespace

// MARK: - TrackSlider

TrackSlider::TrackSlider(QWidget* parent) : QWidget(parent) {
    setFocusPolicy(Qt::NoFocus);
    setMinimumWidth(token("size.adjust.knobWidth") * 4);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    connect(&Theme::instance(), &Theme::changed, this, qOverload<>(&QWidget::update));
}

QSize TrackSlider::sizeHint() const { return QSize(160, token("size.adjust.sliderHeight")); }

void TrackSlider::setRange(double minimum, double maximum) {
    minimum_ = minimum;
    maximum_ = maximum;
    update();
}

void TrackSlider::setValue(double value) {
    // A value past the ends (typed into a field that reaches further) pins the thumb at the end.
    if (minimum_ < maximum_) value = std::clamp(value, minimum_, maximum_);
    if (value_ == value) return;
    value_ = value;
    update();
}

void TrackSlider::setTrack(Track track, double hue, QColor from, QColor to) {
    track_ = track;
    hue_ = hue;
    from_ = from;
    to_ = to;
    update();
}

QList<QColor> TrackSlider::trackColors() const {
    switch (track_) {
    case Track::Plain: return {};
    case Track::Chroma: return {QColor::fromRgbF(0.62f, 0.62f, 0.64f), QColor::fromRgbF(0.86f, 0.18f, 0.20f)};
    case Track::Saturation: return {QColor::fromRgbF(0.55f, 0.55f, 0.56f), hsb(hue_, 0.9, 0.9)};
    case Track::Luminance: return {hsb(hue_, 0.55, 0.18), hsb(hue_, 0.35, 0.95)};
    case Track::Opposing: return {from_, to_};
    case Track::Spectrum: {
        QList<QColor> colors;
        for (int offset = -180; offset <= 180; offset += 30) colors.append(hsb(hue_ + offset, 0.85, 0.9));
        return colors;
    }
    }
    return {};
}

double TrackSlider::fraction() const {
    if (!(maximum_ > minimum_) || !std::isfinite(value_)) return 0;
    return std::min(1.0, std::max(0.0, (value_ - minimum_) / (maximum_ - minimum_)));
}

double TrackSlider::knobCenter() const {
    const double knob = token("size.adjust.knobWidth");
    return knob / 2 + fraction() * std::max(0.0, width() - knob);
}

void TrackSlider::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const QList<QColor> colors = trackColors();
    const double thickness = colors.isEmpty() ? token("size.adjust.plainTrack") : token("size.adjust.colorTrack");
    const QRectF track(0, (height() - thickness) / 2, width(), thickness);
    const double radius = thickness / 2;
    painter.setPen(Qt::NoPen);
    if (!colors.isEmpty()) {
        QLinearGradient gradient(track.topLeft(), track.topRight());
        for (int i = 0; i < colors.size(); ++i) gradient.setColorAt(colors.size() > 1 ? double(i) / (colors.size() - 1) : 0, colors[i]);
        painter.setBrush(gradient);
        painter.drawRoundedRect(track, radius, radius);
        if (color("color.adjust.trackEdge").alpha() > 0) {
            painter.setPen(QPen(color("color.adjust.trackEdge"), 0.5));
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(track, radius, radius);
            painter.setPen(Qt::NoPen);
        }
    } else {
        painter.setBrush(color("color.adjust.track"));
        painter.drawRoundedRect(track, radius, radius);
        QColor fill = color("color.accent");
        if (!isEnabled()) fill.setAlphaF(0.4f);
        painter.setBrush(fill);
        painter.drawRoundedRect(QRectF(track.left(), track.top(), knobCenter(), thickness), radius, radius);
    }
    const double knobWidth = token("size.adjust.knobWidth"), knobHeight = token("size.adjust.knobHeight");
    const double scale = grab_ ? 1.25 : 1;
    const QRectF knob(knobCenter() - knobWidth * scale / 2, (height() - knobHeight * scale) / 2, knobWidth * scale, knobHeight * scale);
    painter.setBrush(color("color.adjust.knobShadow"));
    painter.drawRoundedRect(knob.translated(0, 0.5).adjusted(-0.5, -0.5, 0.5, 0.5), knob.width() / 2, knob.width() / 2);
    painter.setBrush(color("color.adjust.knob"));
    painter.drawRoundedRect(knob, knob.width() / 2, knob.width() / 2);
}

void TrackSlider::moveTo(double x) {
    const double knob = token("size.adjust.knobWidth");
    const double travel = width() - knob;
    const double f = travel > 0 ? std::min(1.0, std::max(0.0, (x - knob / 2) / travel)) : 0;
    const double next = minimum_ + f * (maximum_ - minimum_);
    value_ = next;
    update();
    emit moved(next);
}

void TrackSlider::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton || !isEnabled()) return;
    const double x = event->position().x();
    const double knob = token("size.adjust.knobWidth");
    // On the knob it drags from where it is; on the track it jumps under the pointer first.
    if (std::abs(x - knobCenter()) <= knob / 2 + 3) {
        grab_ = x - knobCenter();
    } else {
        grab_ = 0;
        moveTo(x);
    }
    update();
}

void TrackSlider::mouseMoveEvent(QMouseEvent* event) {
    if (grab_) moveTo(event->position().x() - *grab_);
}

void TrackSlider::mouseReleaseEvent(QMouseEvent*) {
    grab_.reset();
    update();
}

void TrackSlider::mouseDoubleClickEvent(QMouseEvent* event) {
    if (std::abs(event->position().x() - knobCenter()) <= token("size.adjust.knobWidth") / 2 + 3) emit resetRequested();
}

// MARK: - AdjustmentSlider

AdjustmentSlider::AdjustmentSlider(const QString& title, double minimum, double maximum, int decimals, const QString& unit,
                                   bool logarithmic, QWidget* parent)
    : QWidget(parent), minimum_(minimum), maximum_(maximum), decimals_(decimals), logarithmic_(logarithmic) {
    setObjectName(QStringLiteral("AdjustmentSlider"));
    setAccessibleName(title);
    auto* row = new QHBoxLayout(this);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(token("size.adjust.rowSpacing"));
    title_ = new ScrubLabel(title, this);
    title_->setObjectName(QStringLiteral("AdjustmentLabel"));
    title_->setToolTip(tr("Drag sideways to change %1").arg(title));
    const double step = std::pow(10.0, -decimals);
    connect(title_, &ScrubLabel::scrubStarted, this, [this] { scrubRest_ = 0; });
    connect(title_, &ScrubLabel::scrubbed, this, [this, step](double delta) {
        scrubRest_ += delta;
        const int whole = int(std::trunc(scrubRest_));
        if (whole == 0) return;
        scrubRest_ -= whole;
        apply(value_ + whole * step);
    });
    row->addWidget(title_);
    slider_ = new TrackSlider(this);
    slider_->setToolTip(tr("%1. Double-click to reset.").arg(title));
    slider_->setRange(logarithmic ? std::log(minimum) : minimum, logarithmic ? std::log(maximum) : maximum);
    connect(slider_, &TrackSlider::moved, this, [this, step](double position) {
        const double value = logarithmic_ ? std::exp(position) : position;
        apply(std::round(value / step) * step);
    });
    connect(slider_, &TrackSlider::resetRequested, this, [this] {
        if (default_) apply(*default_);
    });
    row->addWidget(slider_, 1);
    auto* field = new StepField(this);
    field_ = field;
    field_->setObjectName(QStringLiteral("AdjustmentField"));
    field_->setAccessibleName(title);
    field_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    field_->setFixedWidth(token("size.adjust.field"));
    field->step = [this, step](int amount) { apply(value_ + (amount > 0 ? 1 : -1) * step * (std::abs(amount) >= 10 ? 10 : 1)); };
    connect(field_, &QLineEdit::editingFinished, this, [this] {
        bool ok = false;
        const double typed = QLocale::c().toDouble(field_->text().trimmed(), &ok);
        if (ok && std::isfinite(typed)) apply(typed);
        else setValue(value_);
    });
    row->addWidget(field_);
    auto* suffix = new QLabel(unit, this);
    suffix->setObjectName(QStringLiteral("AdjustmentUnit"));
    suffix->setFixedWidth(token("size.adjust.unitWidth"));
    row->addWidget(suffix);
}

void AdjustmentSlider::setLabelWidth(int width) { title_->setFixedWidth(width); }

int AdjustmentSlider::labelHint() const { return title_->sizeHint().width(); }

void AdjustmentSlider::setRange(double minimum, double maximum) {
    minimum_ = minimum;
    maximum_ = maximum;
    slider_->setRange(logarithmic_ ? std::log(minimum) : minimum, logarithmic_ ? std::log(maximum) : maximum);
}

void AdjustmentSlider::setSliderRange(double minimum, double maximum) {
    slider_->setRange(logarithmic_ ? std::log(minimum) : minimum, logarithmic_ ? std::log(maximum) : maximum);
}

void AdjustmentSlider::setValue(double value) {
    value_ = value;
    slider_->setValue(logarithmic_ ? std::log(std::max(minimum_, value)) : value);
    if (!field_->hasFocus() || field_->text().isEmpty())
        field_->setText(formatted(value, decimals_));
}

void AdjustmentSlider::apply(double value) {
    const double next = std::min(maximum_, std::max(minimum_, value));
    const bool fieldFocused = field_->hasFocus();
    value_ = next;
    slider_->setValue(logarithmic_ ? std::log(std::max(minimum_, next)) : next);
    if (!fieldFocused) setValue(next);
    else field_->setText(formatted(next, decimals_));
    emit edited(next);
}

// MARK: - Levels

LevelsInputGraph::LevelsInputGraph(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("LevelsHistogram"));
    setAccessibleName(tr("Original RGB histogram"));
    setToolTip(tr("Linear histogram with automatic vertical scaling. Tall spikes may extend beyond the graph; all tones from 0 to 255 remain included."));
    setFixedHeight(token("size.adjust.histogramHeight") + token("size.adjust.handleRow"));
    connect(&Theme::instance(), &Theme::changed, this, qOverload<>(&QWidget::update));
}

QSize LevelsInputGraph::sizeHint() const { return QSize(392, token("size.adjust.histogramHeight") + token("size.adjust.handleRow")); }

void LevelsInputGraph::set(const std::array<double, 256>& bins, LevelsChannel channel, const LevelRange& range) {
    bins_ = bins;
    channel_ = channel;
    range_ = range;
    setAccessibleName(tr("Original %1 histogram").arg(levelsChannelName(channel)));
    update();
}

std::array<double, 3> LevelsInputGraph::handlePositions() const {
    const double gamma = range_.black + (range_.white - range_.black) * std::pow(0.5, range_.gamma);
    return {range_.black, gamma, range_.white};
}

void LevelsInputGraph::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const double graphHeight = token("size.adjust.histogramHeight");
    const QRectF graph(0, 0, width(), graphHeight);
    painter.fillRect(graph, color("color.adjust.histogramBackground"));
    const double peak = levelsHistogramScale(bins_);
    if (peak > 0) {
        QPainterPath path;
        for (int i = 0; i < 256; ++i) {
            const double h = graphHeight * std::min(1.0, std::max(0.0, bins_[size_t(i)] / peak));
            path.addRect(QRectF(i * width() / 256.0, graphHeight - h, width() / 256.0 + 0.1, h));
        }
        painter.setRenderHint(QPainter::Antialiasing, false);
        painter.fillPath(path, channelColor(channel_, false));
        painter.setRenderHint(QPainter::Antialiasing);
    }
    const auto positions = handlePositions();
    const QColor fills[3] = {Qt::black, QColor(128, 128, 128), Qt::white};
    for (int i = 0; i < 3; ++i) paintHandle(painter, positions[size_t(i)] / 255 * width(), graphHeight, fills[i], i == 2);
}

void LevelsInputGraph::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton || event->position().y() < token("size.adjust.histogramHeight")) return;
    const auto positions = handlePositions();
    double best = 1e9;
    for (int i = 0; i < 3; ++i) {
        const double distance = std::abs(positions[size_t(i)] / 255 * width() - event->position().x());
        if (distance < best && distance <= 11) {
            best = distance;
            dragging_ = i;
        }
    }
    if (dragging_ >= 0) drag(event->position().x());
}

void LevelsInputGraph::mouseMoveEvent(QMouseEvent* event) {
    if (dragging_ >= 0) drag(event->position().x());
}

void LevelsInputGraph::mouseReleaseEvent(QMouseEvent*) { dragging_ = -1; }

void LevelsInputGraph::drag(double x) {
    const double value = std::min(255.0, std::max(0.0, x / std::max(1, width()) * 255));
    LevelRange range = range_;
    if (dragging_ == 0) range.black = std::min(range.white - 1, std::round(value));
    else if (dragging_ == 2) range.white = std::max(range.black + 1, std::round(value));
    else {
        const double fraction = std::min(0.999, std::max(0.001, (value - range.black) / (range.white - range.black)));
        range.gamma = std::log(fraction) / std::log(0.5);
    }
    emit rangeEdited(range);
}

LevelsOutputBar::LevelsOutputBar(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("LevelsOutput"));
    setFixedHeight(token("size.adjust.outputGradient") + token("size.adjust.handleRow"));
    connect(&Theme::instance(), &Theme::changed, this, qOverload<>(&QWidget::update));
}

QSize LevelsOutputBar::sizeHint() const { return QSize(392, token("size.adjust.outputGradient") + token("size.adjust.handleRow")); }

void LevelsOutputBar::set(const LevelRange& range) {
    range_ = range;
    update();
}

void LevelsOutputBar::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const double barHeight = token("size.adjust.outputGradient");
    QLinearGradient gradient(0, 0, width(), 0);
    gradient.setColorAt(0, Qt::black);
    gradient.setColorAt(1, Qt::white);
    painter.fillRect(QRectF(0, 0, width(), barHeight), gradient);
    if (color("color.adjust.handleOutline").alpha() > 0) {
        painter.setPen(QPen(Theme::color(QStringLiteral("color.control.barEdge")), 0.5));
        painter.drawRect(QRectF(0.25, 0.25, width() - 0.5, barHeight - 0.5));
    }
    paintHandle(painter, range_.outputBlack / 255 * width(), barHeight, Qt::black, false);
    paintHandle(painter, range_.outputWhite / 255 * width(), barHeight, Qt::white, true);
}

void LevelsOutputBar::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return;
    const double x = event->position().x();
    const double black = std::abs(range_.outputBlack / 255 * width() - x), white = std::abs(range_.outputWhite / 255 * width() - x);
    if (std::min(black, white) > 11) return;
    dragging_ = black <= white ? 0 : 1;
    drag(x);
}

void LevelsOutputBar::mouseMoveEvent(QMouseEvent* event) {
    if (dragging_ >= 0) drag(event->position().x());
}

void LevelsOutputBar::mouseReleaseEvent(QMouseEvent*) { dragging_ = -1; }

void LevelsOutputBar::drag(double x) {
    const double value = std::round(std::min(255.0, std::max(0.0, x / std::max(1, width()) * 255)));
    LevelRange range = range_;
    if (dragging_ == 0) range.outputBlack = value;
    else range.outputWhite = value;
    emit rangeEdited(range);
}

// MARK: - Curves

CurvesGraph::CurvesGraph(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("CurvesGraph"));
    setFixedHeight(token("size.adjust.curvesHeight"));
    connect(&Theme::instance(), &Theme::changed, this, qOverload<>(&QWidget::update));
}

QSize CurvesGraph::sizeHint() const { return QSize(332, token("size.adjust.curvesHeight")); }

void CurvesGraph::setSettings(const CurvesSettings& settings) {
    if (settings.channel != settings_.channel) {
        selected_.reset();
        dragging_.reset();
    }
    settings_ = settings;
    const auto& points = settings_.channels[size_t(settings_.channel)];
    if (selected_ && *selected_ >= points.size()) selected_.reset();
    update();
}

void CurvesGraph::setSelected(std::optional<int> index) {
    selected_ = index;
    update();
    emit selectionChanged();
}

QPointF CurvesGraph::position(const CurvePoint& point) const {
    return QPointF(point.x / 255 * width(), (1 - point.y / 255) * height());
}

void CurvesGraph::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const bool light = Theme::instance().mode() == ThemeMode::Light;
    painter.fillRect(rect(), color("color.adjust.graph"));
    // A color channel's graph runs from its color, top left, to its opposite, bottom right, as in Photoshop.
    if (settings_.channel != LevelsChannel::RGB) {
        const int channel = int(settings_.channel) - 1;
        auto tone = [light](const std::array<double, 3>& c) {
            return light ? QColor::fromRgbF(float(0.73 + c[0] * 0.19), float(0.73 + c[1] * 0.19), float(0.73 + c[2] * 0.19))
                         : QColor::fromRgbF(float(c[0] * 0.32), float(c[1] * 0.27), float(c[2] * 0.36));
        };
        std::array<double, 3> own{}, opposite{};
        for (int i = 0; i < 3; ++i) {
            own[size_t(i)] = i == channel ? 1 : 0;
            opposite[size_t(i)] = 1 - own[size_t(i)];
        }
        QLinearGradient gradient(0, 0, width(), height());
        gradient.setColorAt(0, tone(own));
        gradient.setColorAt(1, tone(opposite));
        painter.fillRect(rect(), gradient);
    }
    painter.setPen(QPen(color("color.adjust.grid"), 1));
    for (int i = 0; i <= 4; ++i) {
        const double f = i / 4.0;
        painter.drawLine(QPointF(f * width(), 0), QPointF(f * width(), height()));
        painter.drawLine(QPointF(0, f * height()), QPointF(width(), f * height()));
    }
    auto curve = [this](int channel) {
        QPainterPath line;
        for (int x = 0; x <= 255; ++x) {
            const QPointF p = position(CurvePoint{double(x), settings_.value(x, channel)});
            if (x == 0) line.moveTo(p);
            else line.lineTo(p);
        }
        return line;
    };
    painter.setBrush(Qt::NoBrush);
    const int current = int(settings_.channel);
    if (settings_.channel == LevelsChannel::RGB)
        for (int channel = 1; channel <= 3; ++channel)
            if (!CurvesSettings::isStraight(settings_.channels[size_t(channel)])) {
                painter.setPen(QPen(channelColor(LevelsChannel(channel), true), 1.5));
                painter.drawPath(curve(channel));
            }
    const QColor own = channelColor(settings_.channel, true);
    painter.setPen(QPen(own, 2));
    painter.drawPath(curve(current));
    painter.setPen(Qt::NoPen);
    const double dot = token("size.adjust.curvePoint");
    const auto& points = settings_.channels[size_t(current)];
    for (int i = 0; i < points.size(); ++i) {
        painter.setBrush(selected_ == i ? color("color.accent") : own);
        painter.drawEllipse(position(points[i]), dot / 2, dot / 2);
    }
}

void CurvesGraph::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return;
    const QPointF at = event->position();
    const double x = std::min(255.0, std::max(0.0, at.x() / std::max(1, width()) * 255));
    const double y = std::min(255.0, std::max(0.0, 255 - at.y() / std::max(1, height()) * 255));
    QList<CurvePoint> points = settings_.channels[size_t(settings_.channel)];
    std::optional<int> nearest;
    double best = 1e9;
    for (int i = 0; i < points.size(); ++i) {
        const double distance = std::hypot(points[i].x - x, points[i].y - y);
        if (distance < best) {
            best = distance;
            nearest = i;
        }
    }
    if (nearest && best < token("size.adjust.curveGrab")) {
        dragging_ = nearest;
    } else if (points.size() < 32 && x > 1 && x < 254
               && std::all_of(points.begin(), points.end(), [x](const CurvePoint& p) { return std::abs(p.x - x) > 1; })) {
        points.append(CurvePoint{x, y});
        std::sort(points.begin(), points.end(), [](const CurvePoint& a, const CurvePoint& b) { return a.x < b.x; });
        settings_.channels[size_t(settings_.channel)] = points;
        for (int i = 0; i < points.size(); ++i)
            if (points[i].x == x) dragging_ = i;
    }
    drag(at);
}

void CurvesGraph::mouseMoveEvent(QMouseEvent* event) { drag(event->position()); }

void CurvesGraph::mouseReleaseEvent(QMouseEvent*) { dragging_.reset(); }

void CurvesGraph::drag(QPointF at) {
    QList<CurvePoint> points = settings_.channels[size_t(settings_.channel)];
    if (!dragging_ || *dragging_ < 0 || *dragging_ >= points.size()) return;
    const int i = *dragging_;
    const double x = std::min(255.0, std::max(0.0, at.x() / std::max(1, width()) * 255));
    const double y = std::min(255.0, std::max(0.0, 255 - at.y() / std::max(1, height()) * 255));
    points[i].y = y;
    if (i > 0 && i < points.size() - 1) points[i].x = std::min(points[i + 1].x - 1, std::max(points[i - 1].x + 1, x));
    settings_.channels[size_t(settings_.channel)] = points;
    selected_ = i;
    update();
    emit selectionChanged();
    emit edited(settings_);
}

// MARK: - Spectrum

SpectrumEditor::SpectrumEditor(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("SpectrumEditor"));
    const int bar = token("size.adjust.spectrum");
    setFixedHeight(bar * 2 + token("size.adjust.spectrumHandles") + 10 + fontMetrics().height() + 5);
    connect(&Theme::instance(), &Theme::changed, this, qOverload<>(&QWidget::update));
}

QSize SpectrumEditor::sizeHint() const { return QSize(412, minimumHeight()); }

void SpectrumEditor::setSettings(const HueSaturationSettings& settings) {
    settings_ = settings;
    update();
}

QRect SpectrumEditor::handlesRect() const {
    const int bar = token("size.adjust.spectrum");
    return QRect(0, bar + 5, width(), token("size.adjust.spectrumHandles"));
}

void SpectrumEditor::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const int bar = token("size.adjust.spectrum");
    const int slices = 72;
    auto spectrum = [&](double top, bool after) {
        QPainterPath clip;
        clip.addRoundedRect(QRectF(0, top, width(), bar), 3, 3);
        painter.save();
        painter.setClipPath(clip);
        const double sliceWidth = double(width()) / slices;
        for (int slice = 0; slice < slices; ++slice) {
            const double hue = double(slice) / slices * 360;
            const double shown = after ? HueSaturation::shiftedHue(hue, settings_) : hue;
            painter.fillRect(QRectF(slice * sliceWidth, top, sliceWidth + 0.5, bar), hsb(shown, 1, 1));
        }
        painter.restore();
    };
    spectrum(0, false);
    const QRect handles = handlesRect();
    const auto values = settings_.band().handles();
    painter.setPen(Qt::NoPen);
    painter.setBrush(color("color.ink"));
    for (int i = 0; i < 4; ++i) {
        const double x = values[size_t(i)] / 360 * width();
        if (i == 1 || i == 2) painter.drawRect(QRectF(x - 1, handles.top(), 2, handles.height()));
        else painter.drawRect(QRectF(x - 3.5, handles.center().y() - 2, 7, 5));
    }
    spectrum(handles.bottom() + 6, true);
    QStringList degrees;
    for (double value : values) degrees << QStringLiteral("%1°").arg(int(std::round(value)));
    painter.setPen(color("color.ink.muted"));
    painter.setFont(Theme::font(FontRole::Caption));
    painter.drawText(QRectF(0, handles.bottom() + 6 + bar + 5, width(), fontMetrics().height()), Qt::AlignCenter,
                     degrees.join(QStringLiteral("   ")));
}

void SpectrumEditor::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton || !handlesRect().adjusted(0, -4, 0, 4).contains(event->position().toPoint())) return;
    const double degrees = std::min(std::max(0.0, event->position().x()), double(width())) / std::max(1, width()) * 360;
    const auto values = settings_.band().handles();
    int nearest = 0;
    double best = 1e9;
    for (int i = 0; i < 4; ++i) {
        const double gap = std::fmod(std::abs(values[size_t(i)] - degrees), 360.0);
        const double distance = std::min(gap, 360 - gap);
        if (distance < best) {
            best = distance;
            nearest = i;
        }
    }
    dragging_ = nearest;
    drag(event->position().x());
}

void SpectrumEditor::mouseMoveEvent(QMouseEvent* event) {
    if (dragging_) drag(event->position().x());
}

void SpectrumEditor::mouseReleaseEvent(QMouseEvent*) { dragging_.reset(); }

void SpectrumEditor::drag(double x) {
    if (width() <= 0 || !dragging_) return;
    HueBand band = settings_.band();
    band.setHandle(*dragging_, std::min(std::max(0.0, x), double(width())) / width() * 360);
    settings_.setBand(band);
    update();
    emit bandEdited(band);
}

// MARK: - GradientBar

GradientBar::GradientBar(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("GradientMapBar"));
    setFixedHeight(token("size.adjust.gradientBar"));
}

QSize GradientBar::sizeHint() const { return QSize(332, token("size.adjust.gradientBar")); }

void GradientBar::setColors(const QColor& from, const QColor& to) {
    from_ = from;
    to_ = to;
    update();
}

void GradientBar::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    QLinearGradient gradient(0, 0, width(), 0);
    gradient.setColorAt(0, from_);
    gradient.setColorAt(1, to_);
    const QRectF box = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    painter.setPen(QPen(color("color.adjust.gradientEdge"), 1));
    painter.setBrush(gradient);
    painter.drawRoundedRect(box, 4, 4);
}

// The eyedropper, with a plus or minus badge for Add and Remove (HueSampleMode).
QIcon eyedropperIcon(int badge) {
    const QIcon base = Icons::get(Icon::ToolEyedropper);
    if (badge == 0) return base;
    QIcon result;
    for (const QIcon::Mode mode : {QIcon::Normal, QIcon::Disabled}) {
        const int size = 16;
        QPixmap pixmap(size * 2, size * 2);
        pixmap.setDevicePixelRatio(2);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing);
        base.paint(&painter, QRect(0, 0, size, size), Qt::AlignCenter, mode);
        const QColor ink = Theme::color(mode == QIcon::Disabled ? QStringLiteral("color.ink.disabled") : QStringLiteral("color.ink"));
        const QRectF dot(size - 8, size - 8, 8, 8);
        painter.setPen(Qt::NoPen);
        painter.setBrush(ink);
        painter.drawEllipse(dot);
        painter.setPen(QPen(Theme::color(QStringLiteral("color.surface.editor")), 1.4));
        painter.drawLine(QPointF(dot.left() + 2, dot.center().y()), QPointF(dot.right() - 2, dot.center().y()));
        if (badge == 1) painter.drawLine(QPointF(dot.center().x(), dot.top() + 2), QPointF(dot.center().x(), dot.bottom() - 2));
        painter.end();
        result.addPixmap(pixmap, mode);
    }
    return result;
}

} // namespace pe
