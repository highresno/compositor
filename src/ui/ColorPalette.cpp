#include "ui/ColorPalette.h"

#include "document/EditorSession.h"
#include "icons/IconProvider.h"
#include "theme/Theme.h"
#include "ui/Controls.h"

#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLinearGradient>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QToolButton>
#include <QVBoxLayout>
#include <cmath>
#include <numbers>

namespace pe {

namespace {

double token(const char* key) { return Theme::size(QString::fromLatin1(key)); }
QColor color(const char* key) { return Theme::color(QString::fromLatin1(key)); }

// A square split into black and white on its diagonal: the colors Reset goes back to.
QIcon defaultColorsIcon() {
    const int side = int(token("size.palette.resetIcon"));
    QPixmap pixmap(QSize(side, side) * 2);
    pixmap.setDevicePixelRatio(2);
    pixmap.fill(Qt::transparent);
    QPainter p(&pixmap);
    p.setRenderHint(QPainter::Antialiasing);
    QPainterPath shape;
    shape.addRoundedRect(QRectF(0.5, 0.5, side - 1, side - 1), 2, 2);
    p.setClipPath(shape);
    p.fillRect(QRectF(0, 0, side, side), Qt::white);
    p.setPen(Qt::NoPen);
    p.setBrush(Qt::black);
    p.drawPolygon(QPolygonF{QPointF(0, 0), QPointF(side, 0), QPointF(0, side)});
    p.setClipping(false);
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(color("color.palette.resetOutline"), 0.75));
    p.drawPath(shape);
    return QIcon(pixmap);
}

// MARK: Picker pieces

class SaturationBrightnessField : public QWidget {
public:
    SaturationBrightnessField(EditorSession* session, QWidget* parent) : QWidget(parent), session_(session) {
        const int side = int(token("size.colorPicker.field"));
        setFixedSize(side, side);
        setCursor(Qt::CrossCursor);
        setAccessibleName(tr("Saturation and brightness"));
    }

protected:
    void paintEvent(QPaintEvent*) override {
        ColorPickerState* picker = session_ ? session_->colorPicker() : nullptr;
        if (!picker) return;
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QRectF area = rect();
        const double radius = token("size.colorPicker.fieldRadius");
        // Flattened before the corners are cut, so the gradients' soft edges don't show at the corners.
        QImage flat(size() * devicePixelRatioF(), QImage::Format_ARGB32_Premultiplied);
        flat.setDevicePixelRatio(devicePixelRatioF());
        {
            QPainter f(&flat);
            QLinearGradient across(area.topLeft(), area.topRight());
            across.setColorAt(0, Qt::white);
            across.setColorAt(1, PickerHSB{picker->hsb().hue, 1, 1}.rgb());
            f.fillRect(area, across);
            QLinearGradient down(area.topLeft(), area.bottomLeft());
            down.setColorAt(0, Qt::transparent);
            down.setColorAt(1, Qt::black);
            f.fillRect(area, down);
        }
        QPainterPath shape;
        shape.addRoundedRect(area, radius, radius);
        p.setClipPath(shape);
        p.drawImage(area, flat);
        p.setClipping(false);
        // The pointer, filled with the color it picks and ringed in white.
        const double knob = token("size.colorPicker.knob");
        const QPointF at(picker->hsb().saturation * width(), (1 - picker->hsb().brightness) * height());
        const QRectF ring(at.x() - knob / 2, at.y() - knob / 2, knob, knob);
        p.setPen(QPen(color("color.colorPicker.knobShadow"), 1));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(ring.adjusted(-0.5, -0.5, 0.5, 0.5));
        p.setPen(QPen(color("color.colorPicker.knobRing"), 2));
        p.setBrush(picker->color());
        p.drawEllipse(ring.adjusted(1, 1, -1, -1));
    }
    void mousePressEvent(QMouseEvent* event) override { pick(event->position()); }
    void mouseMoveEvent(QMouseEvent* event) override {
        if (event->buttons() & Qt::LeftButton) pick(event->position());
    }

private:
    void pick(QPointF point) {
        ColorPickerState* picker = session_ ? session_->colorPicker() : nullptr;
        if (!picker) return;
        PickerHSB hsb = picker->hsb();
        hsb.saturation = std::clamp(point.x() / width(), 0.0, 1.0);
        hsb.brightness = 1 - std::clamp(point.y() / height(), 0.0, 1.0);
        picker->setHSB(hsb);
        emit session_->colorPickerChanged();
    }
    QPointer<EditorSession> session_;
};

// The hue strip, marked by an arrow on each side rather than a knob across it, so the hue stays in view. It answers
// presses a little past its ends, where the arrows reach at red.
class HueStrip : public QWidget {
public:
    HueStrip(EditorSession* session, QWidget* parent) : QWidget(parent), session_(session) {
        setFixedSize(int(token("size.colorPicker.strip") + (token("size.colorPicker.arrowWidth") + token("size.colorPicker.arrowGap")) * 2),
                     int(token("size.colorPicker.field") + token("size.colorPicker.overhang") * 2));
        setAccessibleName(tr("Hue"));
    }

protected:
    void paintEvent(QPaintEvent*) override {
        ColorPickerState* picker = session_ ? session_->colorPicker() : nullptr;
        if (!picker) return;
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const double strip = token("size.colorPicker.strip"), arrowW = token("size.colorPicker.arrowWidth"),
                     arrowH = token("size.colorPicker.arrowHeight"), gap = token("size.colorPicker.arrowGap"),
                     overhang = token("size.colorPicker.overhang"), field = token("size.colorPicker.field");
        const QRectF bar(arrowW + gap, overhang, strip, field);
        QLinearGradient hues(bar.topLeft(), bar.bottomLeft());
        for (int step = 0; step <= 6; ++step) hues.setColorAt(step / 6.0, PickerHSB{360.0 - step * 60, 1, 1}.rgb());
        p.setPen(Qt::NoPen);
        p.setBrush(hues);
        const double radius = token("size.colorPicker.stripRadius");
        p.drawRoundedRect(bar, radius, radius);
        // Kept a little in from the very ends, so at red the arrows stay alongside the color.
        const double markerY = overhang + std::clamp((1 - picker->hsb().hue / 360) * field, 1.0, field - 1);
        const auto arrow = [&](double left, bool flipped) {
            // A round back tapering to a sharp tip, like a pin.
            const double r = arrowH / 2;
            QPainterPath path;
            const QPointF center(flipped ? left + arrowW - r : left + r, markerY);
            const QPointF tip(flipped ? left : left + arrowW, markerY);
            const double reach = std::abs(tip.x() - center.x());
            const double angle = std::acos(r / reach) * 180 / std::numbers::pi;
            path.moveTo(tip);
            const QRectF circle(center.x() - r, center.y() - r, 2 * r, 2 * r);
            if (!flipped) path.arcTo(circle, angle, 360 - 2 * angle);
            else path.arcTo(circle, 180 + angle, 360 - 2 * angle);
            path.closeSubpath();
            p.setBrush(color("color.colorPicker.arrowShadow"));
            p.drawPath(path.translated(0, 0.5));
            p.setBrush(color("color.colorPicker.arrow"));
            p.drawPath(path);
        };
        arrow(0, false);
        arrow(bar.right() + gap, true);
    }
    void mousePressEvent(QMouseEvent* event) override { pick(event->position()); }
    void mouseMoveEvent(QMouseEvent* event) override {
        if (event->buttons() & Qt::LeftButton) pick(event->position());
    }

private:
    void pick(QPointF point) {
        ColorPickerState* picker = session_ ? session_->colorPicker() : nullptr;
        if (!picker) return;
        const double overhang = token("size.colorPicker.overhang"), field = token("size.colorPicker.field");
        PickerHSB hsb = picker->hsb();
        hsb.hue = (1 - std::clamp((point.y() - overhang) / field, 0.0, 1.0)) * 360;
        picker->setHSB(hsb);
        emit session_->colorPickerChanged();
    }
    QPointer<EditorSession> session_;
};

// The new color over the one the picker opened with; clicking the old one goes back to it.
class PickerPreview : public QWidget {
public:
    PickerPreview(EditorSession* session, QWidget* parent) : QWidget(parent), session_(session) {
        const int side = int(token("size.colorPicker.preview"));
        setFixedSize(side, side);
        setToolTip(tr("The color before: click the lower half to go back to it"));
    }

protected:
    void paintEvent(QPaintEvent*) override {
        ColorPickerState* picker = session_ ? session_->colorPicker() : nullptr;
        if (!picker) return;
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const double radius = token("size.colorPicker.fieldRadius");
        QPainterPath shape;
        shape.addRoundedRect(QRectF(rect()), radius, radius);
        p.setClipPath(shape);
        p.fillRect(QRectF(0, 0, width(), height() / 2.0), picker->color());
        p.fillRect(QRectF(0, height() / 2.0, width(), height() / 2.0), picker->original());
        p.setClipping(false);
        p.setPen(QPen(color("color.colorPicker.previewOutline"), 1));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
    }
    void mousePressEvent(QMouseEvent* event) override {
        if (!session_ || event->position().y() < height() / 2.0) return;
        if (ColorPickerState* picker = session_->colorPicker()) session_->sampleIntoColorPicker(picker->original());
    }

private:
    QPointer<EditorSession> session_;
};

} // namespace

// MARK: - PaletteSwatches

PaletteSwatches::PaletteSwatches(EditorSession* session, QWidget* parent) : QWidget(parent), session_(session) {
    setObjectName(QStringLiteral("PaletteSwatches"));
    const auto button = [this](const QString& tip) {
        auto* b = new QToolButton(this);
        b->setObjectName(QStringLiteral("PaletteButton"));
        b->setToolTip(tip);
        b->setAccessibleName(tip);
        b->setFocusPolicy(Qt::NoFocus);
        b->setFixedSize(int(token("size.palette.button")), int(token("size.palette.buttonHeight")));
        return b;
    };
    reset_ = button(tr("Reset colors to black and white (D)"));
    reset_->setIcon(defaultColorsIcon());
    const int reset = int(token("size.palette.resetIcon"));
    reset_->setIconSize(QSize(reset, reset));
    swap_ = button(tr("Swap foreground and background (X)"));
    swap_->setIcon(Icons::get(Icon::SwapColors));
    const int swap = int(token("size.palette.swapIcon"));
    swap_->setIconSize(QSize(swap, swap));
    connect(reset_, &QToolButton::clicked, session_, &EditorSession::resetPaletteColors);
    connect(swap_, &QToolButton::clicked, session_, &EditorSession::swapPaletteColors);
    connect(session_, &EditorSession::paletteChanged, this, qOverload<>(&QWidget::update));
    connect(session_, &EditorSession::activeLayerChanged, this, qOverload<>(&QWidget::update));
    connect(session_, &EditorSession::documentChanged, this, qOverload<>(&QWidget::update));
    const double swatch = token("size.palette.swatch"), offset = token("size.palette.offset");
    const int buttons = int(token("size.palette.button")) * 2 + 2;
    const int top = int(swatch + offset + token("size.palette.spacing"));
    const int left = (std::max(buttons, int(swatch + offset)) - buttons) / 2;
    reset_->move(left, top);
    swap_->move(left + reset_->width() + 2, top);
    setFixedSize(sizeHint());
}

QSize PaletteSwatches::sizeHint() const {
    const double swatch = token("size.palette.swatch"), offset = token("size.palette.offset");
    const int buttons = int(token("size.palette.button")) * 2 + 2;
    return QSize(std::max(buttons, int(swatch + offset)), int(swatch + offset + token("size.palette.spacing") + token("size.palette.buttonHeight")));
}

QRectF PaletteSwatches::swatchRect(bool background) const {
    const double swatch = token("size.palette.swatch"), offset = token("size.palette.offset");
    const double left = (width() - (swatch + offset)) / 2;
    return QRectF(left + (background ? offset : 0), background ? offset : 0, swatch, swatch);
}

void PaletteSwatches::paintEvent(QPaintEvent*) {
    if (!session_) return;
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const double radius = token("size.palette.radius"), gap = token("size.palette.gap");
    const auto swatch = [&](bool background) {
        const QRectF r = swatchRect(background);
        p.setPen(Qt::NoPen);
        p.setBrush(session_->paletteColor(background));
        p.drawRoundedRect(r, radius, radius);
        // The thin outline keeps a color that matches what's behind it visible.
        p.setPen(QPen(color("color.palette.outline"), 1));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), radius - 0.5, radius - 0.5);
    };
    swatch(true);
    // A gap in the color behind, so the foreground reads as sitting on top of it.
    const QRectF front = swatchRect(false).adjusted(-gap, -gap, gap, gap);
    p.setPen(Qt::NoPen);
    p.setBrush(color("color.surface.editor"));
    p.drawRoundedRect(front, radius + gap, radius + gap);
    swatch(false);
}

void PaletteSwatches::mousePressEvent(QMouseEvent* event) {
    if (!session_ || event->button() != Qt::LeftButton) return;
    const QPointF at = event->position();
    // The foreground is on top.
    const bool front = swatchRect(false).contains(at), back = !front && swatchRect(true).contains(at);
    if (!front && !back) return;
    // With a picker open, a swatch is one more color to sample into it, as the canvas is.
    if (ColorPickerState* picker = session_->colorPicker()) {
        Q_UNUSED(picker);
        session_->sampleIntoColorPicker(back ? session_->backgroundColor() : session_->foregroundColor());
        return;
    }
    // Painting a mask, the palette is black or white: a choice of the two rather than a picker.
    if (session_->isMaskSelected()) {
        auto* menu = new QMenu(this);
        menu->setAttribute(Qt::WA_DeleteOnClose);
        menu->setObjectName(QStringLiteral("MaskColorMenu"));
        menu->setTitle(back ? tr("Mask background") : tr("Mask foreground"));
        QPointer<EditorSession> session = session_;
        connect(menu->addAction(tr("Black · Hide")), &QAction::triggered, this, [session, back] {
            if (session) session->setPaletteColor(Qt::black, back);
        });
        connect(menu->addAction(tr("White · Reveal")), &QAction::triggered, this, [session, back] {
            if (session) session->setPaletteColor(Qt::white, back);
        });
        menu->popup(mapToGlobal(swatchRect(back).bottomLeft().toPoint()));
        return;
    }
    session_->openColorPicker(back);
}

// MARK: - ColorPickerPanel

ColorPickerPanel::ColorPickerPanel(EditorSession* session, QWidget* parent) : QDialog(parent, Qt::Tool), session_(session) {
    setObjectName(QStringLiteral("ColorPickerPanel"));
    setModal(false);
    auto* column = new QVBoxLayout(this);
    const int padding = int(token("size.colorPicker.padding"));
    column->setContentsMargins(padding, padding, padding, padding);
    column->setSpacing(16);
    auto* top = new QHBoxLayout;
    top->setSpacing(int(token("size.colorPicker.spacing")));
    field_ = new SaturationBrightnessField(session, this);
    strip_ = new HueStrip(session, this);
    top->addWidget(field_, 0, Qt::AlignTop);
    top->addWidget(strip_, 0, Qt::AlignTop);
    auto* sideWidget = new QWidget(this);
    sideWidget->setFixedSize(int(token("size.colorPicker.sideWidth")), int(token("size.colorPicker.field")));
    auto* side = new QVBoxLayout(sideWidget);
    side->setContentsMargins(0, 0, 0, 0);
    side->setSpacing(0);
    preview_ = new PickerPreview(session, sideWidget);
    side->addWidget(preview_);
    side->addStretch(1);
    auto* grid = new QGridLayout;
    grid->setHorizontalSpacing(8);
    grid->setVerticalSpacing(6);
    const QStringList names{QStringLiteral("R"), QStringLiteral("G"), QStringLiteral("B")};
    const QStringList accessible{tr("Red"), tr("Green"), tr("Blue")};
    for (int i = 0; i < 3; ++i) {
        const auto channel = ColorPickerState::Channel(i);
        auto* label = new ScrubLabel(names[i], sideWidget);
        label->setObjectName(QStringLiteral("CaptionLabel"));
        connect(label, &ScrubLabel::scrubbed, this, [this, channel](double delta) {
            if (ColorPickerState* picker = session_ ? session_->colorPicker() : nullptr) {
                picker->setChannel(channel, picker->channelValue(channel) + int(std::lround(delta)));
                emit session_->colorPickerChanged();
            }
        });
        auto* field = new StepField(sideWidget);
        field->setObjectName(QStringLiteral("PickerField"));
        field->setFixedWidth(int(token("size.colorPicker.channelField")));
        field->setAccessibleName(accessible[i]);
        field->step = [this, channel](int amount) {
            if (ColorPickerState* picker = session_ ? session_->colorPicker() : nullptr) {
                picker->setChannel(channel, picker->channelValue(channel) + amount);
                emit session_->colorPickerChanged();
            }
        };
        connect(field, &QLineEdit::textEdited, this, [this, channel](const QString& text) {
            if (ColorPickerState* picker = session_ ? session_->colorPicker() : nullptr) {
                picker->editChannel(channel, text);
                emit session_->colorPickerChanged();
            }
        });
        connect(field, &QLineEdit::editingFinished, this, [this, channel] {
            if (ColorPickerState* picker = session_ ? session_->colorPicker() : nullptr) {
                picker->finishEditingChannel(channel);
                sync();
            }
        });
        channels_[i] = field;
        grid->addWidget(label, i, 0);
        grid->addWidget(field, i, 1);
    }
    auto* hash = new QLabel(QStringLiteral("#"), sideWidget);
    hash->setObjectName(QStringLiteral("CaptionLabel"));
    hex_ = new QLineEdit(sideWidget);
    hex_->setObjectName(QStringLiteral("PickerHexField"));
    hex_->setFixedWidth(int(token("size.colorPicker.hexField")));
    hex_->setAccessibleName(tr("Hex color"));
    connect(hex_, &QLineEdit::textEdited, this, [this](const QString& text) {
        if (ColorPickerState* picker = session_ ? session_->colorPicker() : nullptr) {
            picker->editHex(text);
            emit session_->colorPickerChanged();
        }
    });
    connect(hex_, &QLineEdit::editingFinished, this, [this] {
        if (ColorPickerState* picker = session_ ? session_->colorPicker() : nullptr) {
            picker->finishEditingHex();
            emit session_->colorPickerChanged();
        }
    });
    grid->addWidget(hash, 3, 0);
    grid->addWidget(hex_, 3, 1);
    side->addLayout(grid);
    top->addWidget(sideWidget, 0, Qt::AlignTop);
    column->addLayout(top);
    auto* line = new QFrame(this);
    line->setObjectName(QStringLiteral("Divider"));
    line->setFixedHeight(int(token("size.divider")));
    column->addWidget(line);
    auto* footer = new QHBoxLayout;
    footer->setSpacing(8);
    auto* hint = new QLabel(tr("Click the canvas to sample"), this);
    hint->setObjectName(QStringLiteral("CaptionLabel"));
    footer->addWidget(hint);
    footer->addStretch(1);
    auto* cancel = new QPushButton(tr("Cancel"), this);
    auto* ok = new QPushButton(tr("OK"), this);
    ok->setObjectName(QStringLiteral("PrimaryButton"));
    ok->setDefault(true);
    connect(cancel, &QPushButton::clicked, this, &ColorPickerPanel::reject);
    connect(ok, &QPushButton::clicked, this, [this] {
        if (hex_->hasFocus()) hex_->clearFocus();
        if (session_) session_->closeColorPicker(true);
    });
    footer->addWidget(cancel);
    footer->addWidget(ok);
    column->addLayout(footer);
    layout()->setSizeConstraint(QLayout::SetFixedSize);
    connect(session_, &EditorSession::colorPickerChanged, this, &ColorPickerPanel::sync);
    sync();
}

void ColorPickerPanel::reject() {
    if (session_ && session_->colorPicker()) session_->closeColorPicker(false);
    else QDialog::reject();
}

void ColorPickerPanel::keyPressEvent(QKeyEvent* event) {
    // Return in a field confirms the picker, as OK does.
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
        if (session_) {
            if (ColorPickerState* picker = session_->colorPicker(); picker && hex_->hasFocus()) picker->finishEditingHex();
            session_->closeColorPicker(true);
        }
        return;
    }
    QDialog::keyPressEvent(event);
}

void ColorPickerPanel::sync() {
    ColorPickerState* picker = session_ ? session_->colorPicker() : nullptr;
    if (!picker) {
        hide();
        return;
    }
    setWindowTitle(picker->background() ? tr("Color Picker (Background Color)") : tr("Color Picker (Foreground Color)"));
    for (int i = 0; i < 3; ++i) {
        const QString draft = picker->channelDraft(ColorPickerState::Channel(i));
        if (channels_[i]->text() != draft) channels_[i]->setText(draft);
    }
    if (hex_->text() != picker->hexDraft()) hex_->setText(picker->hexDraft());
    field_->update();
    strip_->update();
    preview_->update();
}

} // namespace pe
