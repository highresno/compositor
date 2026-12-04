#include "ui/CameraRawPanel.h"

#include "document/EditorSession.h"
#include "icons/IconProvider.h"
#include "theme/Theme.h"
#include "ui/AdjustmentControls.h"
#include "ui/Controls.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScrollArea>
#include <QToolButton>
#include <QVBoxLayout>
#include <cmath>

namespace pe {

namespace {

int token(const char* key) { return Theme::size(QString::fromLatin1(key)); }
QColor color(const char* key) { return Theme::color(QString::fromLatin1(key)); }

QLabel* caption(QWidget* parent, const QString& text = {}) {
    auto* label = new QLabel(text, parent);
    label->setObjectName(QStringLiteral("AdjustmentCaption"));
    label->setWordWrap(true);
    return label;
}

QToolButton* toolToggle(QWidget* parent, const QIcon& icon, const QString& name, const QString& tip) {
    auto* button = new QToolButton(parent);
    button->setObjectName(QStringLiteral("AdjustmentSampler"));
    button->setAccessibleName(name);
    button->setToolTip(tip);
    button->setIcon(icon);
    button->setCheckable(true);
    button->setAutoRaise(true);
    return button;
}

QComboBox* combo(QWidget* parent, const QStringList& items, const QString& tip) {
    auto* box = new QComboBox(parent);
    box->addItems(items);
    box->setToolTip(tip);
    return box;
}

QHBoxLayout* labeled(QVBoxLayout* layout, QWidget* parent, const QString& title, QWidget* control, int labelWidth) {
    auto* row = new QHBoxLayout;
    row->setSpacing(10);
    auto* label = new QLabel(title, parent);
    label->setFixedWidth(labelWidth);
    row->addWidget(label);
    row->addWidget(control);
    row->addStretch(1);
    layout->addLayout(row);
    return row;
}

QColor hsb(double degrees, double saturation, double brightness) {
    double turns = degrees / 360;
    turns -= std::floor(turns);
    return QColor::fromHsvF(float(turns), float(saturation), float(brightness));
}

// MARK: The histogram (CameraRawControls.swift histogram)

class ScopeView : public QWidget {
public:
    std::function<void(bool shadows)> toggleClipping;
    std::function<void(bool vectorscope)> setMode;
    explicit ScopeView(QWidget* parent) : QWidget(parent) {
        setObjectName(QStringLiteral("CameraRawScope"));
        setFixedHeight(token("size.adjust.cameraRawScope"));
    }
    void set(const CameraRawScope& scope, bool vectorscope, bool shadows, bool highlights) {
        scope_ = scope, vectorscope_ = vectorscope, shadows_ = shadows, highlights_ = highlights;
        setToolTip(vectorscope ? tr("Hue around the wheel, saturation outward from the center. Right-click to show the histogram.")
                               : tr("Tones from black on the left to white on the right: blacks, shadows, midtones, highlights, whites. "
                                    "Right-click to show the vectorscope."));
        QWidget::update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        QPainterPath frame;
        frame.addRoundedRect(QRectF(rect()), 4, 4);
        painter.fillPath(frame, color("color.adjust.histogramBackground"));
        painter.setClipPath(frame);
        const QSizeF size = this->size();
        if (!vectorscope_) {
            const double peak = scope_.peak();
            if (peak > 0) {
                const auto ribbon = [&](const std::vector<double>& bins, QColor tint) {
                    if (bins.empty()) return;
                    QPainterPath path;
                    path.moveTo(0, size.height());
                    for (size_t i = 0; i < bins.size(); ++i)
                        path.lineTo(double(i) * size.width() / double(bins.size()), size.height() - size.height() * std::clamp(bins[i] / peak, 0.0, 1.0));
                    path.lineTo(size.width(), size.height());
                    path.closeSubpath();
                    tint.setAlphaF(0.55f);
                    painter.fillPath(path, tint);
                };
                ribbon(scope_.red, color("color.adjust.red"));
                ribbon(scope_.green, color("color.adjust.green"));
                ribbon(scope_.blue, color("color.adjust.blue"));
            }
        } else if (!scope_.vectorscope.empty()) {
            const double peak = *std::max_element(scope_.vectorscope.begin(), scope_.vectorscope.end());
            if (peak > 0) {
                const int side = CameraRawScope::scopeSide;
                const double cell = std::min(size.width(), size.height()) / side;
                const QPointF origin((size.width() - cell * side) / 2, (size.height() - cell * side) / 2);
                QColor ink = palette().color(QPalette::WindowText);
                for (int i = 0; i < side * side; ++i) {
                    if (scope_.vectorscope[size_t(i)] <= 0) continue;
                    const int column = i % side, row = i / side;
                    ink.setAlphaF(float(0.15 + 0.85 * std::min(1.0, scope_.vectorscope[size_t(i)] / peak)));
                    painter.fillRect(QRectF(origin.x() + column * cell, origin.y() + (side - row - 1) * cell, cell + 0.2, cell + 0.2), ink);
                }
            }
        }
        // The clipping indicators: blue for shadows at the left, red for highlights at the right.
        const auto triangle = [&](bool left, bool on) {
            QPainterPath path;
            const double x = left ? 6 : size.width() - 6, d = left ? 1 : -1;
            path.moveTo(x, 6);
            path.lineTo(x + 9 * d, 6);
            path.lineTo(x, 15);
            path.closeSubpath();
            QColor tint = on ? (left ? Theme::color(QStringLiteral("color.control.tintCool")) : Theme::color(QStringLiteral("color.control.tintWarm"))) : palette().color(QPalette::WindowText);
            if (!on) tint.setAlphaF(0.55f);
            painter.fillPath(path, tint);
        };
        triangle(true, shadows_);
        triangle(false, highlights_);
    }
    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() != Qt::LeftButton || event->position().y() > 22) return;
        if (event->position().x() < 24 && toggleClipping) toggleClipping(true);
        else if (event->position().x() > width() - 24 && toggleClipping) toggleClipping(false);
    }
    void contextMenuEvent(QContextMenuEvent* event) override {
        QMenu menu(this);
        QAction* histogram = menu.addAction(tr("Histogram"));
        QAction* vectorscope = menu.addAction(tr("Vectorscope"));
        if (QAction* chosen = menu.exec(event->globalPos()); chosen && setMode) setMode(chosen == vectorscope);
        Q_UNUSED(histogram);
    }

private:
    CameraRawScope scope_;
    bool vectorscope_ = false, shadows_ = false, highlights_ = false;
};

// MARK: The curve (CameraRawColorControls.swift CameraRawCurveControls.curveGraph)

class CurveView : public QWidget {
public:
    std::function<void(const std::function<void(CameraRawSettings&)>&)> edit;
    std::function<void(std::optional<int>)> selectedChanged;
    explicit CurveView(QWidget* parent) : QWidget(parent) {
        setObjectName(QStringLiteral("CameraRawCurve"));
        setFixedHeight(token("size.adjust.cameraRawCurve"));
    }
    void set(const CameraRawCurveSettings& curve, bool point, CameraRawPointChannel channel) {
        if (channel != channel_ || point != point_) selected_.reset();
        curve_ = curve, point_ = point, channel_ = channel;
        setToolTip(point ? tr("Drag a point. Click to add one. Double-click a point to remove it.")
                         : tr("Drag up or down to lift or lower those tones. Drag a divider along the bottom to change which tones each region covers."));
        QWidget::update();
    }
    std::optional<int> selected() const { return selected_; }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        QPainterPath frame;
        frame.addRoundedRect(QRectF(rect()), 4, 4);
        painter.fillPath(frame, color("color.adjust.graph"));
        const QSizeF size = this->size();
        painter.setPen(QPen(color("color.adjust.grid"), 1));
        painter.drawLine(QPointF(0, size.height()), QPointF(size.width(), 0));
        const QColor ink = palette().color(QPalette::WindowText);
        const auto stroke = [&](const std::vector<double>& samples) {
            QPainterPath path;
            for (size_t i = 0; i < samples.size(); ++i) {
                const QPointF p(double(i) / double(std::max<size_t>(1, samples.size() - 1)) * size.width(), (1 - samples[i]) * size.height());
                if (i == 0) path.moveTo(p);
                else path.lineTo(p);
            }
            painter.setPen(QPen(ink, 1.5));
            painter.drawPath(path);
        };
        if (!point_) {
            std::vector<double> samples;
            for (int i = 0; i < 64; ++i) samples.push_back(curve_.parametric(i / 63.0));
            stroke(samples);
            painter.setPen(QPen(ink, 3));
            for (double split : {curve_.shadowSplit, curve_.darkSplit, curve_.lightSplit}) {
                const double x = split / 100 * size.width();
                painter.drawLine(QPointF(x, size.height() - 8), QPointF(x, size.height()));
            }
        } else {
            const auto& points = curve_.points(channel_);
            const auto table = curve_.channelTable(points);
            stroke(std::vector<double>(table.begin(), table.end()));
            painter.setPen(Qt::NoPen);
            for (size_t i = 0; i < points.size(); ++i) {
                painter.setBrush(selected_ == int(i) ? palette().color(QPalette::Highlight) : ink);
                painter.drawEllipse(QPointF(points[i].x() * size.width(), (1 - points[i].y()) * size.height()), 4, 4);
            }
        }
    }
    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() != Qt::LeftButton) return;
        const QPointF at = event->position();
        start_ = at;
        const double x = at.x() / std::max(1, width()), y = 1 - at.y() / std::max(1, height());
        drag_ = Drag{};
        if (!point_) {
            // Along the bottom, the nearest divider; anywhere else, the region under the pointer, raised or lowered as the
            // pointer moves up or down.
            const double tone = x * 100;
            const double splits[3] = {curve_.shadowSplit, curve_.darkSplit, curve_.lightSplit};
            if (at.y() > height() - 18) {
                int nearest = 0;
                for (int i = 1; i < 3; ++i)
                    if (std::abs(splits[i] - tone) < std::abs(splits[nearest] - tone)) nearest = i;
                drag_.divider = nearest;
            } else {
                drag_.region = curve_.region(x);
                drag_.startAmount = curve_.regionValue(drag_.region);
            }
            return;
        }
        // A point under the pointer is taken; anywhere else adds one there and takes that.
        std::vector<QPointF> points = curve_.points(channel_);
        int near = -1;
        for (size_t i = 0; i < points.size(); ++i)
            if (std::hypot(points[i].x() - x, points[i].y() - y) < 0.055 && (near < 0 || std::hypot(points[i].x() - x, points[i].y() - y)
                                                                                       < std::hypot(points[size_t(near)].x() - x, points[size_t(near)].y() - y)))
                near = int(i);
        if (near >= 0) {
            select(near);
            drag_.point = near;
            return;
        }
        if (points.size() >= 16 || x <= 0.01 || x >= 0.99
            || std::any_of(points.begin(), points.end(), [x](const QPointF& p) { return std::abs(p.x() - x) <= 0.01; }))
            return;
        const QPointF added(x, std::clamp(y, 0.0, 1.0));
        points.push_back(added);
        std::sort(points.begin(), points.end(), [](const QPointF& a, const QPointF& b) { return a.x() < b.x(); });
        const int index = int(std::find(points.begin(), points.end(), added) - points.begin());
        store(points);
        select(index);
        drag_.point = index;
    }
    void mouseMoveEvent(QMouseEvent* event) override {
        if (!(event->buttons() & Qt::LeftButton)) return;
        const double x = event->position().x() / std::max(1, width()), y = 1 - event->position().y() / std::max(1, height());
        if (drag_.point >= 0) {
            std::vector<QPointF> points = curve_.points(channel_);
            const size_t i = size_t(drag_.point);
            if (i >= points.size()) return;
            points[i].setY(std::clamp(y, 0.0, 1.0));
            // The ends stay at the ends; the rest keep their order.
            if (i > 0 && i + 1 < points.size()) points[i].setX(std::clamp(x, points[i - 1].x() + 0.01, points[i + 1].x() - 0.01));
            store(points);
        } else if (drag_.divider >= 0) {
            const double value = std::clamp(x * 100, 2.0, 98.0);
            const int which = drag_.divider;
            edit([which, value](CameraRawSettings& s) {
                CameraRawCurveSettings& c = s.curve;
                // Dividers keep their order: shadows before darks before lights.
                if (which == 0) c.shadowSplit = std::min(value, c.darkSplit - 2);
                else if (which == 1) c.darkSplit = std::clamp(value, c.shadowSplit + 2, c.lightSplit - 2);
                else c.lightSplit = std::max(value, c.darkSplit + 2);
            });
        } else if (drag_.region >= 0) {
            const double amount = std::round(std::clamp(drag_.startAmount - (event->position().y() - start_.y()) / std::max(1, height()) * 200, -100.0, 100.0));
            const int region = drag_.region;
            edit([region, amount](CameraRawSettings& s) { s.curve.regionValue(region) = amount; });
        }
    }
    void mouseReleaseEvent(QMouseEvent*) override { drag_ = Drag{}; }
    void mouseDoubleClickEvent(QMouseEvent* event) override {
        if (!point_) return;
        std::vector<QPointF> points = curve_.points(channel_);
        const double x = event->position().x() / std::max(1, width());
        int best = -1;
        for (size_t i = 1; i + 1 < points.size(); ++i)
            if (std::abs(points[i].x() - x) < 0.04 && (best < 0 || std::abs(points[i].x() - x) < std::abs(points[size_t(best)].x() - x))) best = int(i);
        if (best < 0) return;
        points.erase(points.begin() + best);
        select(std::nullopt);
        store(points);
    }

private:
    struct Drag {
        int point = -1, divider = -1, region = -1;
        double startAmount = 0;
    };
    void store(const std::vector<QPointF>& points) {
        const CameraRawPointChannel channel = channel_;
        edit([channel, points](CameraRawSettings& s) { s.curve.points(channel) = points; });
    }
    void select(std::optional<int> index) {
        selected_ = index;
        if (selectedChanged) selectedChanged(index);
        QWidget::update();
    }
    CameraRawCurveSettings curve_;
    bool point_ = false;
    CameraRawPointChannel channel_ = CameraRawPointChannel::RGB;
    std::optional<int> selected_;
    Drag drag_;
    QPointF start_;
};

// MARK: Color Grading's wheel (CameraRawColorControls.swift GradeWheel)

class GradeWheel : public QWidget {
public:
    std::function<void(double hue, double saturation)> changed;
    std::function<void()> reset;
    explicit GradeWheel(QWidget* parent) : QWidget(parent) {
        setObjectName(QStringLiteral("CameraRawGradeWheel"));
        const int side = token("size.adjust.gradeWheel");
        setFixedSize(side, side);
        setToolTip(tr("Drag to set hue and saturation. Double-click to reset this wheel."));
    }
    void set(double hue, double saturation) {
        hue_ = hue, saturation_ = saturation;
        QWidget::update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const double side = std::min(width(), height()), radius = side / 2 - 6;
        const QPointF center(width() / 2.0, height() / 2.0);
        // Hue runs counterclockwise from red at the right, as the drag and the dot measure it.
        QConicalGradient gradient(center, 0);
        for (int i = 0; i <= 12; ++i) gradient.setColorAt(i / 12.0, hsb(i * 30.0, 1, 1));
        painter.setOpacity(0.85);
        painter.setBrush(gradient);
        painter.setPen(Qt::NoPen);
        painter.drawEllipse(center, side / 2 - 1, side / 2 - 1);
        painter.setOpacity(1);
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(Theme::color(QStringLiteral("color.control.knobRing")), 1));
        painter.drawEllipse(center, side / 2 - 1, side / 2 - 1);
        const double angle = hue_ * M_PI / 180, distance = saturation_ / 100 * radius;
        painter.setPen(QPen(Theme::color(QStringLiteral("color.control.knobEdge")), 1));
        painter.setBrush(Theme::color(QStringLiteral("color.control.knob")));
        painter.drawEllipse(center + QPointF(std::cos(angle) * distance, -std::sin(angle) * distance), 5, 5);
    }
    void mousePressEvent(QMouseEvent* event) override { pick(event->position()); }
    void mouseMoveEvent(QMouseEvent* event) override {
        if (event->buttons() & Qt::LeftButton) pick(event->position());
    }
    void mouseDoubleClickEvent(QMouseEvent*) override {
        if (reset) reset();
    }

private:
    void pick(QPointF at) {
        const double side = std::min(width(), height()), radius = side / 2 - 6;
        const double dx = at.x() - width() / 2.0, dy = height() / 2.0 - at.y();
        double degrees = std::atan2(dy, dx) * 180 / M_PI;
        if (degrees < 0) degrees += 360;
        if (changed) changed(degrees, std::min(100.0, std::hypot(dx, dy) / radius * 100));
    }
    double hue_ = 0, saturation_ = 0;
};

// A round swatch, outlined while it's the one chosen.
class Swatch : public QToolButton {
public:
    explicit Swatch(QWidget* parent) : QToolButton(parent) {
        setFixedSize(20, 20);
        setAutoRaise(true);
    }
    void set(QColor fill, bool chosen) {
        fill_ = fill, chosen_ = chosen;
        QWidget::update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(chosen_ ? QPen(Theme::color(QStringLiteral("color.control.swatchChosen")), 2) : QPen(Theme::color(QStringLiteral("color.control.swatchEdge")), 1));
        painter.setBrush(fill_);
        painter.drawEllipse(QRectF(rect()).adjusted(2, 2, -2, -2));
    }

private:
    QColor fill_;
    bool chosen_ = false;
};

} // namespace

// MARK: - The panel

CameraRawPanel::CameraRawPanel(EditorSession* session, QWidget* parent) : QWidget(parent), session_(session) {
    setObjectName(QStringLiteral("CameraRawPanel"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(10);
    buildScope(layout);
    auto* scroll = new QScrollArea(this);
    scroll->setObjectName(QStringLiteral("CameraRawSections"));
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* content = new QWidget(scroll);
    auto* sections = new QVBoxLayout(content);
    sections->setContentsMargins(0, 0, 12, 0);
    sections->setSpacing(12);
    // The original's order: Color Grading right after Color.
    const CameraRawGroup order[] = {CameraRawGroup::Light,  CameraRawGroup::Color,  CameraRawGroup::Grading, CameraRawGroup::Effects,
                                    CameraRawGroup::Curve,  CameraRawGroup::Mixer,  CameraRawGroup::Detail,  CameraRawGroup::Optics,
                                    CameraRawGroup::Geometry, CameraRawGroup::Calibration};
    for (CameraRawGroup group : order) {
        QWidget* body = section(group, sections);
        auto* inner = new QVBoxLayout(body);
        inner->setContentsMargins(18, 0, 0, 0);
        inner->setSpacing(8);
        switch (group) {
        case CameraRawGroup::Light: buildLight(inner); break;
        case CameraRawGroup::Color: buildColor(inner); break;
        case CameraRawGroup::Grading: buildGrading(inner); break;
        case CameraRawGroup::Effects: buildEffects(inner); break;
        case CameraRawGroup::Curve: buildCurve(inner); break;
        case CameraRawGroup::Mixer: buildMixer(inner); break;
        case CameraRawGroup::Detail: buildDetail(inner); break;
        case CameraRawGroup::Optics: buildOptics(inner); break;
        case CameraRawGroup::Geometry: buildGeometry(inner); break;
        case CameraRawGroup::Calibration: buildCalibration(inner); break;
        }
    }
    sections->addStretch(1);
    scroll->setWidget(content);
    layout->addWidget(scroll, 1);
    for (CameraRawGroup group : {CameraRawGroup::Light, CameraRawGroup::Color, CameraRawGroup::Grading}) setExpanded(group, true);
    // One label column for every slider, as wide as the longest title needs.
    int labelWidth = token("size.adjust.cameraRawLabel");
    for (AdjustmentSlider* s : sliders_) labelWidth = std::max(labelWidth, s->labelHint());
    for (AdjustmentSlider* s : sliders_) s->setLabelWidth(labelWidth);
    connect(session_, &EditorSession::adjustmentChanged, this, &CameraRawPanel::sync);
    // Alt let go ends the clipping and sharpen-mask views.
    qApp->installEventFilter(this);
    sync();
}

bool CameraRawPanel::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::KeyRelease && static_cast<QKeyEvent*>(event)->key() == Qt::Key_Alt && session_->adjustmentEdit()
        && (state().clipping || state().sharpenMask))
        view([](CameraRawView& v) {
            v.clipping.reset();
            v.sharpenMask = false;
        });
    return QWidget::eventFilter(watched, event);
}

const CameraRawSettings& CameraRawPanel::raw() const {
    static const CameraRawSettings none;
    const auto* edit = session_->adjustmentEdit();
    return edit ? edit->settings.filter.cameraRaw : none;
}

const CameraRawView& CameraRawPanel::state() const {
    static const CameraRawView none;
    const auto* edit = session_->adjustmentEdit();
    return edit ? edit->cameraRaw : none;
}

void CameraRawPanel::update(const std::function<void(CameraRawSettings&)>& change) {
    const auto* edit = session_->adjustmentEdit();
    if (syncing_ || !edit) return;
    AdjustmentSettings settings = edit->settings;
    change(settings.filter.cameraRaw);
    session_->updateAdjustment(settings, edit->preview);
}

void CameraRawPanel::view(const std::function<void(CameraRawView&)>& change) {
    if (syncing_) return;
    session_->updateCameraRawView(change);
}

void CameraRawPanel::sync() {
    const auto* edit = session_->adjustmentEdit();
    if (!edit) return;
    syncing_ = true;
    for (const auto& show : syncs_) show(edit->settings.filter.cameraRaw, edit->cameraRaw);
    syncing_ = false;
}

void CameraRawPanel::setExpanded(CameraRawGroup group, bool expanded) {
    QWidget* body = bodies_[size_t(group)];
    if (!body) return;
    body->setVisible(expanded);
    sync();
}

bool CameraRawPanel::isExpanded(CameraRawGroup group) const {
    const QWidget* body = bodies_[size_t(group)];
    return body && !body->isHidden();
}

// A section's header: the fold button with its title, then, while the section changes something, its eye and reset.
QWidget* CameraRawPanel::section(CameraRawGroup group, QVBoxLayout* into) {
    const QString name = cameraRawGroupName(group);
    auto* header = new QHBoxLayout;
    header->setSpacing(6);
    auto* fold = new QToolButton(this);
    fold->setObjectName(QStringLiteral("CameraRawSection"));
    fold->setAccessibleName(name);
    fold->setText(name);
    fold->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    fold->setAutoRaise(true);
    QFont font = fold->font();
    font.setBold(true);
    fold->setFont(font);
    header->addWidget(fold);
    header->addStretch(1);
    auto* eye = new QToolButton(this);
    eye->setObjectName(QStringLiteral("CameraRawEye"));
    eye->setAutoRaise(true);
    header->addWidget(eye);
    auto* reset = new QToolButton(this);
    reset->setObjectName(QStringLiteral("CameraRawReset"));
    reset->setAutoRaise(true);
    reset->setIcon(Icons::get(Icon::Reset));
    reset->setToolTip(tr("Reset %1 to its defaults").arg(name));
    reset->setAccessibleName(tr("Reset %1").arg(name));
    header->addWidget(reset);
    into->addLayout(header);
    auto* body = new QWidget(this);
    body->setObjectName(QStringLiteral("CameraRawBody"));
    body->hide();
    into->addWidget(body);
    bodies_[size_t(group)] = body;
    connect(fold, &QToolButton::clicked, this, [this, group] { setExpanded(group, !isExpanded(group)); });
    connect(eye, &QToolButton::clicked, this, [this, group] { session_->setCameraRawGroupShown(group, !state().shown[size_t(group)]); });
    connect(reset, &QToolButton::clicked, this, [this, group] { session_->resetCameraRaw(group); });
    syncs_.append([this, group, fold, eye, reset, name](const CameraRawSettings& s, const CameraRawView& v) {
        fold->setIcon(Icons::get(isExpanded(group) ? Icon::ChevronDown : Icon::ChevronRight));
        const bool adjusts = s.adjusts(group);
        const bool shown = v.shown[size_t(group)];
        eye->setVisible(adjusts);
        reset->setVisible(adjusts);
        eye->setIcon(Icons::get(shown ? Icon::Visible : Icon::Hidden));
        eye->setToolTip(shown ? tr("Hide %1 in the preview").arg(name) : tr("Show %1 in the preview").arg(name));
        eye->setAccessibleName(shown ? tr("Hide %1").arg(name) : tr("Show %1").arg(name));
    });
    return body;
}

AdjustmentSlider* CameraRawPanel::slider(QVBoxLayout* layout, const QString& title, double minimum, double maximum, int decimals, Field field,
                                         double reset, const QString& tip, std::optional<CameraRawClipping> clipping, bool sharpenMask) {
    auto* s = new AdjustmentSlider(title, minimum, maximum, decimals, {}, false, this);
    s->setDefault(reset);
    s->setToolTip(tip);
    s->setAccessibleName(title);
    connect(s, &AdjustmentSlider::edited, this, [this, field, clipping, sharpenMask](double value) {
        // Alt held while dragging shows what clips, or where sharpening lands, instead of the grade.
        const bool alt = QGuiApplication::queryKeyboardModifiers() & Qt::AltModifier;
        if (clipping || sharpenMask || state().clipping || state().sharpenMask) {
            session_->updateCameraRawView([&](CameraRawView& v) {
                v.clipping = clipping && alt ? clipping : std::nullopt;
                v.sharpenMask = sharpenMask && alt;
            });
        }
        update([&](CameraRawSettings& raw) { field(raw) = value; });
    });
    syncs_.append([s, field](const CameraRawSettings& raw, const CameraRawView&) {
        CameraRawSettings copy = raw;
        s->setValue(field(copy));
    });
    sliders_.append(s);
    layout->addWidget(s);
    return s;
}

QLabel* CameraRawPanel::heading(QVBoxLayout* layout, const QString& text) {
    auto* label = new QLabel(text, this);
    label->setObjectName(QStringLiteral("CameraRawHeading"));
    QFont font = label->font();
    font.setWeight(QFont::DemiBold);
    label->setFont(font);
    label->setContentsMargins(0, 4, 0, 0);
    layout->addWidget(label);
    return label;
}

void CameraRawPanel::buildScope(QVBoxLayout* layout) {
    auto* scope = new ScopeView(this);
    layout->addWidget(scope);
    auto* readout = caption(this);
    readout->setObjectName(QStringLiteral("CameraRawReadout"));
    readout->setToolTip(tr("Red, green, and blue of the pixel under the pointer."));
    layout->addWidget(readout);
    scope->toggleClipping = [this](bool shadows) {
        view([shadows](CameraRawView& v) {
            if (shadows) v.showsShadowClipping = !v.showsShadowClipping;
            else v.showsHighlightClipping = !v.showsHighlightClipping;
        });
    };
    scope->setMode = [this](bool vectorscope) { view([vectorscope](CameraRawView& v) { v.vectorscope = vectorscope; }); };
    const auto showReadout = [this, readout] {
        const auto& value = state().readout;
        readout->setText(value ? QStringLiteral("R %1   G %2   B %3").arg((*value)[0]).arg((*value)[1]).arg((*value)[2])
                               : QStringLiteral("R —   G —   B —"));
    };
    connect(session_, &EditorSession::cameraRawReadoutChanged, this, showReadout);
    syncs_.append([scope, showReadout](const CameraRawSettings&, const CameraRawView& v) {
        scope->set(v.scope, v.vectorscope, v.showsShadowClipping, v.showsHighlightClipping);
        showReadout();
    });
}

// MARK: Light, Color and Effects (CameraRawControls.swift)

void CameraRawPanel::buildLight(QVBoxLayout* l) {
    using C = CameraRawClipping;
    slider(l, tr("Exposure"), -5, 5, 2, [](CameraRawSettings& s) -> double& { return s.exposure; }, 0,
           tr("Brightens or darkens the whole picture, in stops of light. Hold Alt to see clipped highlights."), C::Highlights);
    slider(l, tr("Contrast"), -100, 100, 0, [](CameraRawSettings& s) -> double& { return s.contrast; }, 0,
           tr("Makes light and dark tones more or less different, mostly around the middle."));
    slider(l, tr("Highlights"), -100, 100, 0, [](CameraRawSettings& s) -> double& { return s.highlights; }, 0,
           tr("Adjusts the bright parts of the picture. Hold Alt to see clipped highlights."), C::Highlights);
    slider(l, tr("Shadows"), -100, 100, 0, [](CameraRawSettings& s) -> double& { return s.shadows; }, 0,
           tr("Adjusts the dark parts of the picture. Hold Alt to see clipped shadows."), C::Shadows);
    slider(l, tr("Whites"), -100, 100, 0, [](CameraRawSettings& s) -> double& { return s.whites; }, 0,
           tr("Sets the brightest point. Hold Alt to see clipped highlights."), C::Highlights);
    slider(l, tr("Blacks"), -100, 100, 0, [](CameraRawSettings& s) -> double& { return s.blacks; }, 0,
           tr("Sets the darkest point. Hold Alt to see clipped shadows."), C::Shadows);
}

void CameraRawPanel::buildColor(QVBoxLayout* l) {
    const QString tip = tr("Auto balances the average color. Custom follows Temperature and Tint.");
    auto* balance = combo(this, {cameraRawWhiteBalanceName(CameraRawWhiteBalance::Custom), cameraRawWhiteBalanceName(CameraRawWhiteBalance::Auto)}, tip);
    balance->setObjectName(QStringLiteral("CameraRawWhiteBalance"));
    QHBoxLayout* row = labeled(l, this, tr("White Balance"), balance, token("size.adjust.cameraRawLabel"));
    auto* dropper = toolToggle(this, Icons::get(Icon::ToolEyedropper), tr("White Balance Selector"), tr("Click a pixel that should be neutral."));
    dropper->setObjectName(QStringLiteral("CameraRawWhiteBalanceSelector"));
    row->insertWidget(2, dropper);
    auto* hint = caption(this, tr("Click the original layer. Click the eyedropper again to stop."));
    l->addWidget(hint);
    connect(balance, &QComboBox::activated, this, [this](int index) {
        if (index == 1) session_->applyCameraRawAutoWhiteBalance();
        else update([](CameraRawSettings& s) { s.whiteBalance = CameraRawWhiteBalance::Custom; });
    });
    connect(dropper, &QToolButton::clicked, this, [this] {
        const bool on = !state().samplesWhiteBalance;
        view([on](CameraRawView& v) {
            v = CameraRawView(v);
            v.samplesWhiteBalance = on;
            v.samplesDefringe = v.samplesPointColor = v.targetsCurve = v.targetsMixer = v.drawingGuide = false;
        });
    });
    AdjustmentSlider* temperature = slider(l, tr("Temperature"), -100, 100, 0, [](CameraRawSettings& s) -> double& { return s.temperature; }, 0,
                                           tr("Shifts the picture from blue to yellow."));
    temperature->slider()->setTrack(TrackSlider::Track::Opposing, 0, QColor::fromRgbF(0.22f, 0.46f, 0.95f), QColor::fromRgbF(0.98f, 0.82f, 0.18f));
    AdjustmentSlider* tint = slider(l, tr("Tint"), -100, 100, 0, [](CameraRawSettings& s) -> double& { return s.tint; }, 0,
                                    tr("Shifts the picture from green to mauve."));
    tint->slider()->setTrack(TrackSlider::Track::Opposing, 0, QColor::fromRgbF(0.28f, 0.70f, 0.34f), QColor::fromRgbF(0.70f, 0.40f, 0.64f));
    // Temperature and Tint by hand make the balance Custom again.
    for (AdjustmentSlider* s : {temperature, tint})
        connect(s, &AdjustmentSlider::edited, this, [this] {
            if (raw().whiteBalance != CameraRawWhiteBalance::Custom) update([](CameraRawSettings& s) { s.whiteBalance = CameraRawWhiteBalance::Custom; });
        });
    slider(l, tr("Vibrance"), -100, 100, 0, [](CameraRawSettings& s) -> double& { return s.vibrance; }, 0,
           tr("Strengthens quiet colors more than colors that are already strong, and protects skin tones."))
        ->slider()
        ->setTrack(TrackSlider::Track::Chroma);
    slider(l, tr("Saturation"), -100, 100, 0, [](CameraRawSettings& s) -> double& { return s.saturation; }, 0,
           tr("Strengthens or weakens every color by the same amount."))
        ->slider()
        ->setTrack(TrackSlider::Track::Chroma);
    syncs_.append([balance, dropper, hint](const CameraRawSettings& s, const CameraRawView& v) {
        balance->setCurrentIndex(int(s.whiteBalance));
        dropper->setChecked(v.samplesWhiteBalance);
        hint->setVisible(v.samplesWhiteBalance);
    });
}

void CameraRawPanel::buildEffects(QVBoxLayout* l) {
    using S = CameraRawSettings;
    slider(l, tr("Texture"), -100, 100, 0, [](S& s) -> double& { return s.texture; }, 0, tr("Adds or softens small detail."));
    slider(l, tr("Clarity"), -100, 100, 0, [](S& s) -> double& { return s.clarity; }, 0, tr("Adds or softens contrast along broader shapes."));
    slider(l, tr("Dehaze"), -100, 100, 0, [](S& s) -> double& { return s.dehaze; }, 0, tr("Clears haze when raised, and adds haze when lowered."));
    const auto indented = [this, l] {
        auto* box = new QWidget(this);
        auto* inner = new QVBoxLayout(box);
        inner->setContentsMargins(16, 0, 0, 0);
        inner->setSpacing(8);
        l->addWidget(box);
        return inner;
    };
    heading(l, tr("Glow"));
    slider(l, tr("Glow"), 0, 100, 0, [](S& s) -> double& { return s.glow; }, 0, tr("Spreads a glow from the bright areas."));
    QStringList glowStyles;
    for (int i = 0; i <= int(CameraRawGlowStyle::Halation); ++i) glowStyles << cameraRawGlowStyleName(CameraRawGlowStyle(i));
    auto* glowStyle = combo(this, glowStyles, tr("Diffusion is soft and wide, Bloom is tighter, and Halation is a red fringe."));
    glowStyle->setObjectName(QStringLiteral("CameraRawGlowStyle"));
    labeled(l, this, tr("Style"), glowStyle, token("size.adjust.cameraRawLabel"));
    connect(glowStyle, &QComboBox::activated, this, [this](int i) { update([i](S& s) { s.glowStyle = CameraRawGlowStyle(i); }); });
    QVBoxLayout* glow = indented();
    slider(glow, tr("Range"), -100, 100, 0, [](S& s) -> double& { return s.glowRange; }, 0,
           tr("Chooses how bright an area must be to glow. Has no effect until Glow is raised."));
    slider(glow, tr("Spread"), -100, 100, 0, [](S& s) -> double& { return s.glowSpread; }, 0,
           tr("Sets how far the glow reaches. Has no effect until Glow is raised."));
    slider(glow, tr("Warmth"), -100, 100, 0, [](S& s) -> double& { return s.glowWarmth; }, 0,
           tr("Shifts the glow from cool to warm. Halation stays red. Has no effect until Glow is raised."));
    heading(l, tr("Vignette"));
    slider(l, tr("Amount"), -100, 100, 0, [](S& s) -> double& { return s.vignetteAmount; }, 0,
           tr("Darkens or lightens the edges. The center does not change."));
    QStringList vignetteStyles;
    for (int i = 0; i <= int(CameraRawVignetteStyle::PaintOverlay); ++i) vignetteStyles << cameraRawVignetteStyleName(CameraRawVignetteStyle(i));
    auto* vignetteStyle = combo(this, vignetteStyles,
                                tr("Highlight Priority protects bright edges. Color Priority also reduces color. Paint Overlay covers the edges evenly."));
    vignetteStyle->setObjectName(QStringLiteral("CameraRawVignetteStyle"));
    labeled(l, this, tr("Style"), vignetteStyle, token("size.adjust.cameraRawLabel"));
    connect(vignetteStyle, &QComboBox::activated, this, [this](int i) { update([i](S& s) { s.vignetteStyle = CameraRawVignetteStyle(i); }); });
    QVBoxLayout* vignette = indented();
    slider(vignette, tr("Midpoint"), 0, 100, 0, [](S& s) -> double& { return s.vignetteMidpoint; }, 50,
           tr("Sets where the vignette begins, from the center outward."));
    slider(vignette, tr("Roundness"), -100, 100, 0, [](S& s) -> double& { return s.vignetteRoundness; }, 0,
           tr("Makes the vignette rounder or more square."));
    slider(vignette, tr("Feather"), 0, 100, 0, [](S& s) -> double& { return s.vignetteFeather; }, 50, tr("Softens the edge of the vignette."));
    slider(vignette, tr("Highlights"), 0, 100, 0, [](S& s) -> double& { return s.vignetteHighlights; }, 0,
           tr("Protects bright pixels while a dark vignette is applied. Used by Highlight Priority."));
    heading(l, tr("Grain"));
    slider(l, tr("Amount"), 0, 100, 0, [](S& s) -> double& { return s.grainAmount; }, 0, tr("Adds film grain, strongest in the middle tones."));
    slider(l, tr("Size"), 0, 100, 0, [](S& s) -> double& { return s.grainSize; }, 25, tr("Makes the grain coarser or finer."));
    slider(l, tr("Roughness"), 0, 100, 0, [](S& s) -> double& { return s.grainRoughness; }, 50, tr("Makes the grain smoother or more uneven."));
    syncs_.append([glowStyle, vignetteStyle](const S& s, const CameraRawView&) {
        glowStyle->setCurrentIndex(int(s.glowStyle));
        vignetteStyle->setCurrentIndex(int(s.vignetteStyle));
    });
}

// MARK: Curve, Color Mixer and Color Grading (CameraRawColorControls.swift)

void CameraRawPanel::buildCurve(QVBoxLayout* l) {
    auto* page = new SegmentedControl({tr("Parametric"), tr("Point")}, this);
    page->setObjectName(QStringLiteral("CameraRawCurvePage"));
    page->setToolTip(tr("Parametric lifts tonal regions. Point places anchors on the curve."));
    l->addWidget(page);
    auto* channel = new SegmentedControl({tr("RGB"), tr("Red"), tr("Green"), tr("Blue")}, this);
    channel->setObjectName(QStringLiteral("CameraRawPointChannel"));
    channel->setToolTip(tr("RGB changes brightness. Red, green, and blue also shift the color."));
    l->addWidget(channel);
    auto* graph = new CurveView(this);
    l->addWidget(graph);
    graph->edit = [this](const std::function<void(CameraRawSettings&)>& change) { update(change); };
    connect(page, &SegmentedControl::picked, this, [this](int index) { view([index](CameraRawView& v) { v.pointCurve = index == 1; }); });
    connect(channel, &SegmentedControl::picked, this,
            [this](int index) { view([index](CameraRawView& v) { v.pointChannel = CameraRawPointChannel(index); }); });
    auto* parametric = new QWidget(this);
    auto* p = new QVBoxLayout(parametric);
    p->setContentsMargins(0, 0, 0, 0);
    p->setSpacing(8);
    using C = CameraRawSettings;
    slider(p, tr("Highlights"), -100, 100, 0, [](C& s) -> double& { return s.curve.highlights; }, 0, tr("Lifts or lowers the brightest tones."));
    slider(p, tr("Lights"), -100, 100, 0, [](C& s) -> double& { return s.curve.lights; }, 0, tr("Lifts or lowers the light tones."));
    slider(p, tr("Darks"), -100, 100, 0, [](C& s) -> double& { return s.curve.darks; }, 0, tr("Lifts or lowers the dark tones."));
    slider(p, tr("Shadows"), -100, 100, 0, [](C& s) -> double& { return s.curve.shadows; }, 0, tr("Lifts or lowers the darkest tones."));
    l->addWidget(parametric);
    auto* pointPage = new QWidget(this);
    auto* q = new QVBoxLayout(pointPage);
    q->setContentsMargins(0, 0, 0, 0);
    q->setSpacing(8);
    auto* inOut = caption(this);
    inOut->setToolTip(tr("Input and output of the selected curve point."));
    q->addWidget(inOut);
    auto* preset = combo(this, {tr("Custom"), tr("Linear"), tr("Medium Contrast"), tr("Strong Contrast")},
                         tr("Replaces this curve with a straight line or a contrast curve."));
    preset->setObjectName(QStringLiteral("CameraRawCurvePreset"));
    labeled(q, this, tr("Preset"), preset, token("size.adjust.cameraRawLabel"));
    connect(preset, &QComboBox::activated, this, [this](int index) {
        if (index == 0) return;
        const std::vector<QPointF> points = index == 1 ? CameraRawCurveSettings::linear()
            : index == 2                                ? CameraRawCurveSettings::mediumContrast()
                                                        : CameraRawCurveSettings::strongContrast();
        const CameraRawPointChannel which = state().pointChannel;
        update([&](C& s) { s.curve.points(which) = points; });
    });
    AdjustmentSlider* refine = slider(q, tr("Refine Saturation"), -100, 100, 0, [](C& s) -> double& { return s.curve.refineSaturation; }, 0,
                                      tr("How much the curve also changes color strength. Zero matches Photoshop; lower keeps it to brightness, "
                                         "higher adds more color."));
    l->addWidget(pointPage);
    auto* target = toolToggle(this, Icons::get(Icon::TargetedAdjustment), tr("Targeted Adjustment"),
                              tr("Drag on the picture to move the curve for the tone under the pointer."));
    target->setObjectName(QStringLiteral("CameraRawCurveTarget"));
    target->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    target->setText(tr("Targeted Adjustment"));
    l->addWidget(target, 0, Qt::AlignLeft);
    connect(target, &QToolButton::clicked, this, [this] {
        const bool on = !state().targetsCurve;
        view([on](CameraRawView& v) {
            v.targetsCurve = on;
            v.targetsMixer = v.samplesWhiteBalance = v.samplesDefringe = v.samplesPointColor = v.drawingGuide = false;
        });
    });
    const auto showSelected = [this, graph, inOut] {
        const auto selected = graph->selected();
        const auto& points = raw().curve.points(state().pointChannel);
        if (selected && *selected < int(points.size())) {
            const QPointF point = points[size_t(*selected)];
            inOut->setText(tr("In %1   Out %2").arg(std::lround(point.x() * 255)).arg(std::lround(point.y() * 255)));
            inOut->show();
        } else {
            inOut->hide();
        }
    };
    graph->selectedChanged = [showSelected](std::optional<int>) { showSelected(); };
    syncs_.append([page, channel, graph, parametric, pointPage, preset, refine, target, showSelected](const C& s, const CameraRawView& v) {
        page->setCurrent(v.pointCurve ? 1 : 0);
        channel->setCurrent(int(v.pointChannel));
        channel->setVisible(v.pointCurve);
        graph->set(s.curve, v.pointCurve, v.pointChannel);
        parametric->setVisible(!v.pointCurve);
        pointPage->setVisible(v.pointCurve);
        const auto& points = s.curve.points(v.pointChannel);
        preset->setCurrentIndex(points == CameraRawCurveSettings::linear()           ? 1
                                : points == CameraRawCurveSettings::mediumContrast() ? 2
                                : points == CameraRawCurveSettings::strongContrast() ? 3
                                                                                     : 0);
        refine->setVisible(v.pointChannel == CameraRawPointChannel::RGB);
        target->setChecked(v.targetsCurve);
        showSelected();
    });
}

void CameraRawPanel::buildMixer(QVBoxLayout* l) {
    auto* page = new SegmentedControl({tr("HSL"), tr("Color"), tr("Point Color")}, this);
    page->setObjectName(QStringLiteral("CameraRawMixerPage"));
    page->setToolTip(tr("HSL lists every color. Color edits one family. Point Color adjusts a color you pick."));
    l->addWidget(page);
    connect(page, &SegmentedControl::picked, this, [this](int index) { view([index](CameraRawView& v) { v.mixerPage = index; }); });
    using M = CameraRawMixerSettings;
    // A family's track: neighboring hues for Hue, gray to its color for Saturation, dark to light for Luminance.
    const auto familyTrack = [](TrackSlider* track, int family, int tab) {
        const double hue = M::centers[size_t(family)];
        if (tab == 1) track->setTrack(TrackSlider::Track::Saturation, hue);
        else if (tab == 2) track->setTrack(TrackSlider::Track::Opposing, 0, hsb(hue, 0.55, 0.18), hsb(hue, 0.35, 0.95));
        else track->setTrack(TrackSlider::Track::Opposing, 0, hsb(hue - 50, 0.85, 0.9), hsb(hue + 50, 0.85, 0.9));
    };
    const auto values = [](CameraRawSettings& s, int tab) -> std::array<double, 8>& {
        return tab == 1 ? s.mixer.saturation : tab == 2 ? s.mixer.luminance : s.mixer.hue;
    };
    // HSL: a component, then the eight families.
    auto* hsl = new QWidget(this);
    auto* h = new QVBoxLayout(hsl);
    h->setContentsMargins(0, 0, 0, 0);
    h->setSpacing(8);
    auto* tab = new SegmentedControl({tr("Hue"), tr("Saturation"), tr("Luminance")}, this);
    tab->setObjectName(QStringLiteral("CameraRawMixerTab"));
    tab->setToolTip(tr("Hue shifts the color, Saturation its strength, and Luminance its brightness."));
    h->addWidget(tab);
    connect(tab, &SegmentedControl::picked, this, [this](int index) { view([index](CameraRawView& v) { v.mixerTab = index; }); });
    QList<AdjustmentSlider*> families;
    for (int family = 0; family < M::familyCount; ++family) {
        AdjustmentSlider* s = slider(
            h, tr(M::names[size_t(family)]), -100, 100, 0,
            [this, values, family](CameraRawSettings& raw) -> double& { return values(raw, state().mixerTab)[size_t(family)]; }, 0, {});
        families.append(s);
    }
    l->addWidget(hsl);
    // Color: one family at a time, chosen by its swatch.
    auto* colorPage = new QWidget(this);
    auto* c = new QVBoxLayout(colorPage);
    c->setContentsMargins(0, 0, 0, 0);
    c->setSpacing(8);
    auto* swatchRow = new QHBoxLayout;
    QList<Swatch*> swatches;
    for (int family = 0; family < M::familyCount; ++family) {
        auto* swatch = new Swatch(this);
        swatch->setToolTip(tr("Edit %1.").arg(tr(M::names[size_t(family)])));
        swatchRow->addWidget(swatch);
        swatches.append(swatch);
        connect(swatch, &QToolButton::clicked, this, [this, family] { view([family](CameraRawView& v) { v.mixerSwatch = family; }); });
    }
    swatchRow->addStretch(1);
    c->addLayout(swatchRow);
    QList<AdjustmentSlider*> colorSliders;
    const QString colorTips[3] = {tr("Shifts the selected color family around the wheel."), tr("Makes the selected color family stronger or quieter."),
                                  tr("Makes the selected color family lighter or darker.")};
    const QString colorTitles[3] = {tr("Hue"), tr("Saturation"), tr("Luminance")};
    for (int component = 0; component < 3; ++component)
        colorSliders.append(slider(
            c, colorTitles[component], -100, 100, 0,
            [this, values, component](CameraRawSettings& raw) -> double& { return values(raw, component)[size_t(std::clamp(state().mixerSwatch, 0, 7))]; },
            0, colorTips[component]));
    l->addWidget(colorPage);
    // Point Color: picked colors, each with its own shifts and reach.
    auto* pointPage = new QWidget(this);
    auto* p = new QVBoxLayout(pointPage);
    p->setContentsMargins(0, 0, 0, 0);
    p->setSpacing(8);
    auto* pointRow = new QHBoxLayout;
    auto* dropper = toolToggle(this, Icons::get(Icon::ToolEyedropper), tr("Pick Point Color"), tr("Click the picture to save a color. Up to eight colors."));
    dropper->setObjectName(QStringLiteral("CameraRawPointColorPicker"));
    pointRow->addWidget(dropper);
    connect(dropper, &QToolButton::clicked, this, [this] {
        const bool on = !state().samplesPointColor;
        view([on](CameraRawView& v) {
            v.samplesPointColor = on;
            v.samplesWhiteBalance = v.samplesDefringe = v.targetsCurve = v.targetsMixer = v.drawingGuide = false;
        });
    });
    QList<Swatch*> points;
    for (int i = 0; i < M::maximumPoints; ++i) {
        auto* swatch = new Swatch(this);
        swatch->setToolTip(tr("Select this picked color."));
        pointRow->addWidget(swatch);
        points.append(swatch);
        connect(swatch, &QToolButton::clicked, this, [this, i] { view([i](CameraRawView& v) { v.pointIndex = i; }); });
    }
    pointRow->addStretch(1);
    p->addLayout(pointRow);
    auto* pointControls = new QWidget(this);
    auto* pc = new QVBoxLayout(pointControls);
    pc->setContentsMargins(0, 0, 0, 0);
    pc->setSpacing(8);
    const auto pointField = [this](double CameraRawPointColor::*member) {
        return [this, member](CameraRawSettings& raw) -> double& {
            static double none = 0;
            const int index = state().pointIndex;
            if (index < 0 || index >= int(raw.mixer.points.size())) return none = 0;
            return raw.mixer.points[size_t(index)].*member;
        };
    };
    AdjustmentSlider* hueShift = slider(pc, tr("Hue Shift"), -100, 100, 0, pointField(&CameraRawPointColor::hueShift), 0,
                                        tr("Shifts the picked color around the color wheel."));
    AdjustmentSlider* saturationShift = slider(pc, tr("Saturation Shift"), -100, 100, 0, pointField(&CameraRawPointColor::saturationShift), 0,
                                               tr("Makes the picked color stronger or quieter."));
    AdjustmentSlider* luminanceShift = slider(pc, tr("Luminance Shift"), -100, 100, 0, pointField(&CameraRawPointColor::luminanceShift), 0,
                                              tr("Makes the picked color lighter or darker."));
    slider(pc, tr("Hue Range"), 5, 180, 0, pointField(&CameraRawPointColor::hueRange), 30, tr("How far in hue the adjustment reaches."));
    slider(pc, tr("Saturation Range"), 0.05, 1, 2, pointField(&CameraRawPointColor::saturationRange), 0.4,
           tr("How far in saturation the adjustment reaches."));
    slider(pc, tr("Luminance Range"), 0.05, 1, 2, pointField(&CameraRawPointColor::luminanceRange), 0.4,
           tr("How far in brightness the adjustment reaches."));
    auto* visualize = new QCheckBox(tr("Visualize Range"), this);
    visualize->setObjectName(QStringLiteral("CameraRawVisualizeRange"));
    visualize->setToolTip(tr("Dims the picture outside this color's range. It is not kept when you press OK."));
    pc->addWidget(visualize);
    connect(visualize, &QCheckBox::toggled, this, [this](bool on) {
        const int index = state().pointIndex;
        update([index, on](CameraRawSettings& s) {
            if (index >= 0 && index < int(s.mixer.points.size())) s.mixer.points[size_t(index)].visualize = on;
        });
    });
    p->addWidget(pointControls);
    l->addWidget(pointPage);
    auto* target = toolToggle(this, Icons::get(Icon::TargetedAdjustment), tr("Targeted Adjustment"),
                              tr("Drag a color in the picture. Nearby color families move together."));
    target->setObjectName(QStringLiteral("CameraRawMixerTarget"));
    target->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    target->setText(tr("Targeted Adjustment"));
    l->addWidget(target, 0, Qt::AlignLeft);
    connect(target, &QToolButton::clicked, this, [this] {
        const bool on = !state().targetsMixer;
        view([on](CameraRawView& v) {
            v.targetsMixer = on;
            v.targetsCurve = v.samplesWhiteBalance = v.samplesDefringe = v.samplesPointColor = v.drawingGuide = false;
        });
    });
    syncs_.append([=](const CameraRawSettings& s, const CameraRawView& v) {
        page->setCurrent(v.mixerPage);
        hsl->setVisible(v.mixerPage == 0);
        colorPage->setVisible(v.mixerPage == 1);
        pointPage->setVisible(v.mixerPage == 2);
        tab->setCurrent(v.mixerTab);
        const QString component = v.mixerTab == 1 ? tr("Saturation") : v.mixerTab == 2 ? tr("Luminance") : tr("Hue");
        for (int family = 0; family < families.size(); ++family) {
            familyTrack(families[family]->slider(), family, v.mixerTab);
            families[family]->setToolTip(tr("%1 of %2.").arg(component, tr(M::names[size_t(family)])));
        }
        const int swatch = std::clamp(v.mixerSwatch, 0, 7);
        for (int family = 0; family < swatches.size(); ++family) swatches[family]->set(hsb(M::centers[size_t(family)], 0.8, 0.9), family == swatch);
        for (int component = 0; component < 3; ++component) familyTrack(colorSliders[component]->slider(), swatch, component);
        for (int i = 0; i < points.size(); ++i) {
            const bool exists = i < int(s.mixer.points.size());
            points[i]->setVisible(exists);
            if (exists) {
                const CameraRawPointColor& point = s.mixer.points[size_t(i)];
                points[i]->set(hsb(point.hue, point.saturation, point.luminance), i == v.pointIndex);
            }
        }
        dropper->setChecked(v.samplesPointColor);
        const bool hasPoint = v.pointIndex >= 0 && v.pointIndex < int(s.mixer.points.size());
        pointControls->setVisible(hasPoint);
        if (hasPoint) {
            const CameraRawPointColor& point = s.mixer.points[size_t(v.pointIndex)];
            hueShift->slider()->setTrack(TrackSlider::Track::Opposing, 0, hsb(point.hue - 50, 0.85, 0.9), hsb(point.hue + 50, 0.85, 0.9));
            saturationShift->slider()->setTrack(TrackSlider::Track::Saturation, point.hue);
            luminanceShift->slider()->setTrack(TrackSlider::Track::Opposing, 0, hsb(point.hue, 0.55, 0.18), hsb(point.hue, 0.35, 0.95));
            visualize->setChecked(point.visualize);
        }
        target->setChecked(v.targetsMixer);
    });
}

void CameraRawPanel::buildGrading(QVBoxLayout* l) {
    const QStringList pages{tr("Three-Way"), tr("Shadows"), tr("Midtones"), tr("Highlights"), tr("Global")};
    auto* page = combo(this, pages, tr("Three-Way shows shadows, midtones, and highlights. The other choices show one wheel."));
    page->setObjectName(QStringLiteral("CameraRawGradePage"));
    auto* top = new QHBoxLayout;
    top->addWidget(page);
    top->addStretch(1);
    l->addLayout(top);
    connect(page, &QComboBox::activated, this, [this](int index) { view([index](CameraRawView& v) { v.gradePage = index; }); });
    auto* wheels = new QHBoxLayout;
    wheels->setSpacing(18);
    // Four columns, wheel 0 shadows, 1 midtones, 2 highlights, 3 global; the page decides which show.
    QList<QWidget*> columns;
    const QString titles[4] = {tr("Shadows"), tr("Midtones"), tr("Highlights"), tr("Global")};
    for (int index = 0; index < 4; ++index) {
        auto* column = new QWidget(this);
        auto* v = new QVBoxLayout(column);
        v->setContentsMargins(0, 0, 0, 0);
        v->setSpacing(4);
        auto* title = caption(this, titles[index]);
        title->setAlignment(Qt::AlignHCenter);
        title->setToolTip(tr("Drag inside the wheel. Angle sets hue, distance sets saturation."));
        v->addWidget(title);
        auto* wheel = new GradeWheel(this);
        wheel->setAccessibleName(titles[index]);
        v->addWidget(wheel, 0, Qt::AlignHCenter);
        auto* numbers = caption(this);
        numbers->setAlignment(Qt::AlignHCenter);
        numbers->setToolTip(tr("Hue and saturation of this wheel."));
        v->addWidget(numbers);
        auto* luminance = new TrackSlider(this);
        luminance->setRange(-100, 100);
        luminance->setToolTip(tr("Brightness added by this wheel."));
        luminance->setFixedWidth(token("size.adjust.gradeWheel") + 10);
        v->addWidget(luminance, 0, Qt::AlignHCenter);
        wheels->addWidget(column);
        columns.append(column);
        wheel->changed = [this, index](double hue, double saturation) {
            update([&](CameraRawSettings& s) {
                s.grading.wheel(index).hue = hue;
                s.grading.wheel(index).saturation = saturation;
            });
        };
        wheel->reset = [this, index] {
            update([&](CameraRawSettings& s) {
                s.grading.wheel(index).hue = 0;
                s.grading.wheel(index).saturation = 0;
            });
        };
        connect(luminance, &TrackSlider::moved, this, [this, index](double value) {
            update([&](CameraRawSettings& s) { s.grading.wheel(index).luminance = std::round(value); });
        });
        connect(luminance, &TrackSlider::resetRequested, this, [this, index] { update([&](CameraRawSettings& s) { s.grading.wheel(index).luminance = 0; }); });
        syncs_.append([wheel, numbers, luminance, index](const CameraRawSettings& s, const CameraRawView&) {
            const CameraRawGradeWheel& w = s.grading.wheel(index);
            wheel->set(w.hue, w.saturation);
            numbers->setText(QStringLiteral("%1°  %2").arg(std::lround(w.hue)).arg(std::lround(w.saturation)));
            luminance->setValue(w.luminance);
        });
    }
    wheels->addStretch(1);
    l->addLayout(wheels);
    using S = CameraRawSettings;
    slider(l, tr("Blending"), 0, 100, 0, [](S& s) -> double& { return s.grading.blending; }, 50, tr("Controls how much the three tonal wheels overlap."));
    slider(l, tr("Balance"), -100, 100, 0, [](S& s) -> double& { return s.grading.balance; }, 0, tr("Shifts the wheels toward shadows or highlights."));
    syncs_.append([page, columns](const S&, const CameraRawView& v) {
        page->setCurrentIndex(v.gradePage);
        // Three-Way shows shadows, midtones and highlights; a single page its own wheel (page 1 is shadows).
        for (int index = 0; index < 4; ++index) columns[index]->setVisible(v.gradePage == 0 ? index < 3 : index == v.gradePage - 1);
    });
}

// MARK: Detail, Optics, Geometry and Calibration (CameraRawDetailOpticsControls.swift, CameraRawGeometryCalibrationControls.swift)

void CameraRawPanel::buildDetail(QVBoxLayout* l) {
    using S = CameraRawSettings;
    heading(l, tr("Sharpening"));
    slider(l, tr("Amount"), 0, 150, 0, [](S& s) -> double& { return s.detail.sharpenAmount; }, 0, tr("Controls how strong the sharpening is."));
    slider(l, tr("Radius"), 0, 100, 0, [](S& s) -> double& { return s.detail.sharpenRadius; }, 10,
           tr("How far from each edge the sharpening reaches, in pixels."));
    slider(l, tr("Detail"), 0, 100, 0, [](S& s) -> double& { return s.detail.sharpenDetail; }, 25, tr("Emphasizes fine texture over broader edges."));
    slider(l, tr("Masking"), 0, 100, 0, [](S& s) -> double& { return s.detail.sharpenMasking; }, 0,
           tr("Limits sharpening to stronger edges. Hold Alt to see the mask."), std::nullopt, true);
    heading(l, tr("Noise Reduction"));
    slider(l, tr("Luminance"), 0, 100, 0, [](S& s) -> double& { return s.detail.noiseLuminance; }, 0, tr("Smooths grain and noise in brightness."));
    AdjustmentSlider* luminanceDetail = slider(l, tr("Luminance Detail"), 0, 100, 0, [](S& s) -> double& { return s.detail.noiseLuminanceDetail; }, 50,
                                               tr("Preserves fine texture while luminance noise is reduced."));
    AdjustmentSlider* luminanceContrast = slider(l, tr("Luminance Contrast"), 0, 100, 0,
                                                 [](S& s) -> double& { return s.detail.noiseLuminanceContrast; }, 0,
                                                 tr("Keeps local contrast after luminance smoothing."));
    slider(l, tr("Color"), 0, 100, 0, [](S& s) -> double& { return s.detail.noiseColor; }, 0, tr("Smooths colored speckles."));
    AdjustmentSlider* colorDetail = slider(l, tr("Color Detail"), 0, 100, 0, [](S& s) -> double& { return s.detail.noiseColorDetail; }, 50,
                                           tr("Preserves colored edges while color noise is reduced."));
    AdjustmentSlider* colorSmoothness = slider(l, tr("Color Smoothness"), 0, 100, 0, [](S& s) -> double& { return s.detail.noiseColorSmoothness; }, 50,
                                               tr("Makes the color smoothing softer or tighter."));
    syncs_.append([=](const S& s, const CameraRawView&) {
        luminanceDetail->setEnabled(s.detail.noiseLuminance > 0);
        luminanceContrast->setEnabled(s.detail.noiseLuminance > 0);
        colorDetail->setEnabled(s.detail.noiseColor > 0);
        colorSmoothness->setEnabled(s.detail.noiseColor > 0);
    });
}

void CameraRawPanel::buildOptics(QVBoxLayout* l) {
    using S = CameraRawSettings;
    auto* chromatic = new QCheckBox(tr("Remove Chromatic Aberration"), this);
    chromatic->setObjectName(QStringLiteral("CameraRawRemoveChromaticAberration"));
    chromatic->setToolTip(tr("Pulls red and blue fringes apart toward the center to reduce color edging."));
    l->addWidget(chromatic);
    auto* profile = new QCheckBox(tr("Enable Lens Profile Corrections"), this);
    profile->setObjectName(QStringLiteral("CameraRawLensProfile"));
    profile->setToolTip(tr("Applies generic profile strength when camera metadata is not available."));
    l->addWidget(profile);
    connect(chromatic, &QCheckBox::toggled, this, [this](bool on) { update([on](S& s) { s.optics.removeChromaticAberration = on; }); });
    connect(profile, &QCheckBox::toggled, this, [this](bool on) { update([on](S& s) { s.optics.enableLensProfile = on; }); });
    auto* profileBox = new QWidget(this);
    auto* pb = new QVBoxLayout(profileBox);
    pb->setContentsMargins(0, 0, 0, 0);
    pb->setSpacing(8);
    pb->addWidget(caption(this, tr("No lens metadata on this layer. Profile sliders set generic correction strength.")));
    slider(pb, tr("Distortion"), 0, 100, 0, [](S& s) -> double& { return s.optics.profileDistortion; }, 100,
           tr("How much of the profile distortion correction is applied."));
    slider(pb, tr("Vignetting"), 0, 100, 0, [](S& s) -> double& { return s.optics.profileVignetting; }, 100,
           tr("How much of the profile vignetting correction is applied."));
    l->addWidget(profileBox);
    heading(l, tr("Manual"));
    slider(l, tr("Distortion"), -100, 100, 0, [](S& s) -> double& { return s.optics.distortion; }, 0, tr("Straightens barrel or pincushion bending."));
    auto* defringe = toolToggle(this, Icons::get(Icon::ToolEyedropper), tr("Defringe Selector"), tr("Click a purple or green fringe to set its hue range."));
    defringe->setObjectName(QStringLiteral("CameraRawDefringeSelector"));
    auto* defringeLabel = new QLabel(tr("Defringe"), this);
    auto* defringeRow = new QHBoxLayout;
    defringeLabel->setFixedWidth(token("size.adjust.cameraRawLabel"));
    defringeRow->addWidget(defringeLabel);
    defringeRow->addWidget(defringe);
    defringeRow->addStretch(1);
    l->addLayout(defringeRow);
    auto* defringeHint = caption(this, tr("Click the fringe on the layer. Click the eyedropper again to stop."));
    l->addWidget(defringeHint);
    connect(defringe, &QToolButton::clicked, this, [this] {
        const bool on = !state().samplesDefringe;
        view([on](CameraRawView& v) {
            v.samplesDefringe = on;
            v.samplesWhiteBalance = v.samplesPointColor = v.targetsCurve = v.targetsMixer = v.drawingGuide = false;
        });
    });
    const auto hueRange = [this, l](const QString& title, double CameraRawOpticsSettings::*low, double CameraRawOpticsSettings::*high, double lowReset,
                                    double highReset) {
        auto* box = new QWidget(this);
        auto* v = new QVBoxLayout(box);
        v->setContentsMargins(token("size.adjust.cameraRawLabel") + 10, 0, 0, 0);
        v->setSpacing(4);
        v->addWidget(caption(this, title));
        auto* row = new QHBoxLayout;
        for (const auto& [name, member, reset] : {std::tuple{tr("Low"), low, lowReset}, std::tuple{tr("High"), high, highReset}}) {
            auto* label = caption(this, name);
            row->addWidget(label);
            auto* track = new TrackSlider(this);
            track->setRange(0, 360);
            track->setToolTip(name == tr("Low") ? tr("Start of the hue range, in degrees.") : tr("End of the hue range, in degrees."));
            row->addWidget(track, 1);
            const auto field = member;
            const double back = reset;
            connect(track, &TrackSlider::moved, this, [this, field](double value) { update([&](S& s) { s.optics.*field = std::round(value); }); });
            connect(track, &TrackSlider::resetRequested, this, [this, field, back] { update([&](S& s) { s.optics.*field = back; }); });
            syncs_.append([track, field](const S& s, const CameraRawView&) { track->setValue(s.optics.*field); });
        }
        v->addLayout(row);
        l->addWidget(box);
    };
    slider(l, tr("Purple Amount"), 0, 100, 0, [](S& s) -> double& { return s.optics.purpleAmount; }, 0,
           tr("Weakens purple fringes inside the purple hue range."));
    hueRange(tr("Purple Hue"), &CameraRawOpticsSettings::purpleHueLow, &CameraRawOpticsSettings::purpleHueHigh, 270, 310);
    slider(l, tr("Green Amount"), 0, 100, 0, [](S& s) -> double& { return s.optics.greenAmount; }, 0, tr("Weakens green fringes inside the green hue range."));
    hueRange(tr("Green Hue"), &CameraRawOpticsSettings::greenHueLow, &CameraRawOpticsSettings::greenHueHigh, 60, 120);
    slider(l, tr("Vignetting"), -100, 100, 0, [](S& s) -> double& { return s.optics.vignetteAmount; }, 0,
           tr("Brightens or darkens the corners to counter lens falloff."));
    slider(l, tr("Midpoint"), 0, 100, 0, [](S& s) -> double& { return s.optics.vignetteMidpoint; }, 50, tr("Moves the vignette correction inward or outward."));
    syncs_.append([=](const S& s, const CameraRawView& v) {
        chromatic->setChecked(s.optics.removeChromaticAberration);
        profile->setChecked(s.optics.enableLensProfile);
        profileBox->setVisible(s.optics.enableLensProfile);
        defringe->setChecked(v.samplesDefringe);
        defringeHint->setVisible(v.samplesDefringe);
    });
}

void CameraRawPanel::buildGeometry(QVBoxLayout* l) {
    using S = CameraRawSettings;
    heading(l, tr("Upright"));
    auto* upright = new SegmentedControl({tr("Off"), tr("Guided")}, this);
    upright->setObjectName(QStringLiteral("CameraRawUpright"));
    upright->setToolTip(tr("Off leaves the picture as it is. Guided straightens from lines you draw on the picture."));
    l->addWidget(upright);
    connect(upright, &SegmentedControl::picked, this, [this](int index) {
        update([index](S& s) { s.geometry.upright = index == 1 ? CameraRawUpright::Guided : CameraRawUpright::Off; });
        if (index != 1) view([](CameraRawView& v) { v.drawingGuide = false; });
    });
    auto* guided = new QWidget(this);
    auto* g = new QVBoxLayout(guided);
    g->setContentsMargins(0, 0, 0, 0);
    g->setSpacing(6);
    auto* draw = toolToggle(this, Icons::get(Icon::GuideLine), tr("Draw Guides"), tr("Draw two or more lines on the preview that should be level or vertical."));
    draw->setObjectName(QStringLiteral("CameraRawDrawGuides"));
    draw->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    draw->setText(tr("Draw Guides"));
    g->addWidget(draw, 0, Qt::AlignLeft);
    auto* drawHint = caption(this, tr("Drag on the layer to place a guide. Draw at least two lines."));
    g->addWidget(drawHint);
    auto* clear = new QPushButton(tr("Clear Guides"), this);
    clear->setObjectName(QStringLiteral("CameraRawClearGuides"));
    clear->setToolTip(tr("Remove every guide line."));
    g->addWidget(clear, 0, Qt::AlignLeft);
    l->addWidget(guided);
    connect(draw, &QToolButton::clicked, this, [this] {
        const bool on = !state().drawingGuide;
        view([on](CameraRawView& v) {
            v.drawingGuide = on;
            v.samplesWhiteBalance = v.samplesDefringe = v.samplesPointColor = v.targetsCurve = v.targetsMixer = false;
        });
    });
    connect(clear, &QPushButton::clicked, this, [this] { update([](S& s) { s.geometry.guides.clear(); }); });
    auto* projection = combo(this, {tr("Perspective"), tr("Rectilinear")}, tr("Perspective allows stronger keystone. Rectilinear keeps the warp gentler."));
    projection->setObjectName(QStringLiteral("CameraRawProjection"));
    labeled(l, this, tr("Projection"), projection, token("size.adjust.cameraRawLabel"));
    connect(projection, &QComboBox::activated, this, [this](int i) { update([i](S& s) { s.geometry.projection = CameraRawProjection(i); }); });
    const struct {
        const char* title;
        double CameraRawGeometrySettings::*member;
        double low, high;
        const char* tip;
    } rows[] = {
        {QT_TR_NOOP("Vertical"), &CameraRawGeometrySettings::vertical, -100, 100, QT_TR_NOOP("Straightens vertical lines toward the center.")},
        {QT_TR_NOOP("Horizontal"), &CameraRawGeometrySettings::horizontal, -100, 100, QT_TR_NOOP("Straightens horizontal lines toward the center.")},
        {QT_TR_NOOP("Rotate"), &CameraRawGeometrySettings::rotate, -45, 45, QT_TR_NOOP("Rotates the picture around its center.")},
        {QT_TR_NOOP("Aspect"), &CameraRawGeometrySettings::aspect, -100, 100, QT_TR_NOOP("Stretches width relative to height.")},
        {QT_TR_NOOP("Scale"), &CameraRawGeometrySettings::scale, -100, 100, QT_TR_NOOP("Zooms the transformed picture within the frame.")},
        {QT_TR_NOOP("Offset X"), &CameraRawGeometrySettings::offsetX, -100, 100, QT_TR_NOOP("Moves the picture left or right.")},
        {QT_TR_NOOP("Offset Y"), &CameraRawGeometrySettings::offsetY, -100, 100, QT_TR_NOOP("Moves the picture up or down.")},
    };
    for (const auto& row : rows) {
        const auto member = row.member;
        slider(l, tr(row.title), row.low, row.high, 0, [member](S& s) -> double& { return s.geometry.*member; }, 0, tr(row.tip));
    }
    auto* constrain = new QCheckBox(tr("Constrain Crop"), this);
    constrain->setObjectName(QStringLiteral("CameraRawConstrainCrop"));
    constrain->setToolTip(tr("Crops empty edges after the transform and fits the result back into the frame."));
    l->addWidget(constrain);
    connect(constrain, &QCheckBox::toggled, this, [this](bool on) { update([on](S& s) { s.geometry.constrainCrop = on; }); });
    syncs_.append([=](const S& s, const CameraRawView& v) {
        const bool isGuided = s.geometry.upright == CameraRawUpright::Guided;
        upright->setCurrent(isGuided ? 1 : 0);
        guided->setVisible(isGuided);
        draw->setChecked(v.drawingGuide);
        drawHint->setVisible(v.drawingGuide);
        clear->setVisible(!s.geometry.guides.empty());
        projection->setCurrentIndex(int(s.geometry.projection));
        constrain->setChecked(s.geometry.constrainCrop);
    });
}

void CameraRawPanel::buildCalibration(QVBoxLayout* l) {
    using S = CameraRawSettings;
    QStringList versions;
    for (int version = 1; version <= 6; ++version) versions << cameraRawProcessName(version);
    auto* process = combo(this, versions, tr("Chooses how strongly the calibration sliders below are applied. Version 6 is the current default."));
    process->setObjectName(QStringLiteral("CameraRawProcess"));
    labeled(l, this, tr("Process"), process, token("size.adjust.cameraRawLabel"));
    auto* summary = caption(this);
    l->addWidget(summary);
    connect(process, &QComboBox::activated, this, [this](int i) { update([i](S& s) { s.calibration.process = i + 1; }); });
    heading(l, tr("Shadows"));
    slider(l, tr("Tint"), -100, 100, 0, [](S& s) -> double& { return s.calibration.shadowTint; }, 0, tr("Adds green or magenta to the darkest tones."));
    heading(l, tr("Red Primary"));
    slider(l, tr("Hue"), -100, 100, 0, [](S& s) -> double& { return s.calibration.redHue; }, 0, tr("Shifts how red is interpreted."));
    slider(l, tr("Saturation"), -100, 100, 0, [](S& s) -> double& { return s.calibration.redSaturation; }, 0, tr("Strengthens or weakens the red primary."));
    heading(l, tr("Green Primary"));
    slider(l, tr("Hue"), -100, 100, 0, [](S& s) -> double& { return s.calibration.greenHue; }, 0, tr("Shifts how green is interpreted."));
    slider(l, tr("Saturation"), -100, 100, 0, [](S& s) -> double& { return s.calibration.greenSaturation; }, 0,
           tr("Strengthens or weakens the green primary."));
    heading(l, tr("Blue Primary"));
    slider(l, tr("Hue"), -100, 100, 0, [](S& s) -> double& { return s.calibration.blueHue; }, 0, tr("Shifts how blue is interpreted."));
    slider(l, tr("Saturation"), -100, 100, 0, [](S& s) -> double& { return s.calibration.blueSaturation; }, 0, tr("Strengthens or weakens the blue primary."));
    syncs_.append([process, summary](const S& s, const CameraRawView&) {
        process->setCurrentIndex(s.calibration.process - 1);
        summary->setText(cameraRawProcessSummary(s.calibration.process));
    });
}

} // namespace pe
