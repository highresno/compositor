#include "ui/AppearancePanel.h"

#include "document/EditorSession.h"
#include "icons/IconProvider.h"
#include "theme/Theme.h"
#include "ui/Controls.h"

#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QToolButton>
#include <QVBoxLayout>

#include <cmath>

namespace pe {

namespace {

int token(const char* key) { return Theme::size(QString::fromLatin1(key)); }

QFrame* divider(QWidget* parent) {
    auto* line = new QFrame(parent);
    line->setObjectName(QStringLiteral("Divider"));
    line->setFixedHeight(token("size.divider"));
    return line;
}

// A paint as a small swatch: a color, a gradient's two colors, or a red slash for none.
QPixmap paintSwatch(const VectorPaint& paint, int side, qreal dpr) {
    QPixmap pixmap(QSize(side, side) * dpr);
    pixmap.setDevicePixelRatio(dpr);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    const QRectF box(0.5, 0.5, side - 1, side - 1);
    // A checkerboard under the paint, so transparency shows.
    const int cell = std::max(2, side / 4);
    for (int y = 0; y < side; y += cell)
        for (int x = 0; x < side; x += cell)
            painter.fillRect(QRect(x, y, cell, cell), ((x + y) / cell) % 2 ? Theme::color(QStringLiteral("color.thumbnail.checkerAlternate"))
                                                                             : Theme::color(QStringLiteral("color.thumbnail.checkerBase")));
    if (paint.kind == PaintKind::None) {
        painter.fillRect(box, Theme::color(QStringLiteral("color.surface.editor")));
        painter.setPen(QPen(Theme::color(QStringLiteral("color.danger")), 1.5));
        painter.drawLine(box.bottomLeft(), box.topRight());
    } else {
        painter.setOpacity(paint.opacity);
        painter.fillRect(box, paint.brush(box));
        painter.setOpacity(1);
    }
    painter.setPen(QPen(Theme::color(QStringLiteral("color.ink.disabled")), 1));
    painter.setBrush(Qt::NoBrush);
    painter.drawRoundedRect(box, 3, 3);
    return pixmap;
}

void showPaint(QToolButton* button, const VectorPaint& paint) {
    const int side = button->width() - 4;
    button->setIcon(QIcon(paintSwatch(paint, side, button->devicePixelRatioF())));
    button->setIconSize(QSize(side, side));
}

VectorPaint solidPaint(const QColor& color) {
    VectorPaint paint = VectorPaint::solid(color);
    return paint;
}

QString describe(const VectorPaint& paint) {
    switch (paint.kind) {
    case PaintKind::None: return AppearancePanel::tr("None");
    case PaintKind::Solid: return paint.color.name(QColor::HexRgb).toUpper();
    case PaintKind::Linear: return AppearancePanel::tr("Linear gradient");
    case PaintKind::Radial: return AppearancePanel::tr("Radial gradient");
    }
    return {};
}

// One entry of the stack: its swatch, name and paint; a click picks it, the box shows or hides it.
class EntryRow : public QWidget {
public:
    EntryRow(const QString& title, const QString& detail, const VectorPaint& paint, bool picked, QWidget* parent) : QWidget(parent) {
        setProperty("appearanceRow", true);
        setAttribute(Qt::WA_StyledBackground);
        setProperty("picked", picked);
        setCursor(Qt::PointingHandCursor);
        auto* row = new QHBoxLayout(this);
        row->setContentsMargins(token("size.appearance.rowPadding"), 3, token("size.appearance.rowPadding"), 3);
        row->setSpacing(token("size.appearance.rowSpacing"));
        visible = new QCheckBox(this);
        visible->setObjectName(QStringLiteral("AppearanceVisible"));
        visible->setChecked(paint.kind != PaintKind::None);
        visible->setFocusPolicy(Qt::NoFocus);
        visible->setToolTip(AppearancePanel::tr("Show or hide"));
        row->addWidget(visible);
        swatch = new QToolButton(this);
        swatch->setObjectName(QStringLiteral("AppearanceSwatch"));
        swatch->setFixedSize(token("size.appearance.swatch"), token("size.appearance.swatch"));
        swatch->setFocusPolicy(Qt::NoFocus);
        swatch->setAutoRaise(true);
        showPaint(swatch, paint);
        row->addWidget(swatch);
        auto* text = new QLabel(QStringLiteral("%1  <span style='color:%3'>%2</span>")
                                    .arg(title.toHtmlEscaped(), detail.toHtmlEscaped(), Theme::color(QStringLiteral("color.ink.disabled")).name()),
                                this);
        text->setTextFormat(Qt::RichText);
        row->addWidget(text, 1);
    }
    QCheckBox* visible = nullptr;
    QToolButton* swatch = nullptr;
    std::function<void()> picked;

protected:
    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && picked) picked();
    }
};

QComboBox* combo(QWidget* parent, const QString& name, const QStringList& items, const QString& tip) {
    auto* box = new QComboBox(parent);
    box->setObjectName(name);
    box->addItems(items);
    box->setToolTip(tip);
    box->setFocusPolicy(Qt::NoFocus);
    return box;
}

QToolButton* colorButton(QWidget* parent, const QString& name, const QString& tip) {
    auto* button = new QToolButton(parent);
    button->setObjectName(name);
    button->setFixedSize(token("size.appearance.swatch") + 4, token("size.appearance.swatch") + 4);
    button->setToolTip(tip);
    button->setAccessibleName(tip);
    button->setFocusPolicy(Qt::NoFocus);
    button->setAutoRaise(true);
    return button;
}

} // namespace

AppearancePanel::AppearancePanel(EditorSession* session, QWidget* parent) : QWidget(parent), session_(session) {
    setObjectName(QStringLiteral("AppearancePanel"));
    setAttribute(Qt::WA_StyledBackground);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    // The title, what it applies to, and the stack's buttons.
    auto* header = new QWidget(this);
    auto* headerRow = new QHBoxLayout(header);
    headerRow->setContentsMargins(token("size.layersPanel.headerPaddingLeft"), token("size.layersPanel.headerPaddingY"),
                                  token("size.layersPanel.headerPaddingRight"), token("size.layersPanel.headerPaddingY") / 2);
    headerRow->setSpacing(2);
    auto* title = new QLabel(tr("Appearance"), header);
    title->setObjectName(QStringLiteral("LayersPanelHeader"));
    title->setFont(Theme::font(FontRole::ControlStrong));
    headerRow->addWidget(title);
    headerRow->addStretch(1);
    layout->addWidget(header);
    subject_ = new QLabel(this);
    subject_->setObjectName(QStringLiteral("CaptionLabel"));
    subject_->setContentsMargins(token("size.layersPanel.headerPaddingLeft"), 0, token("size.layersPanel.headerPaddingRight"), 4);
    layout->addWidget(subject_);

    stack_ = new QWidget(this);
    stackLayout_ = new QVBoxLayout(stack_);
    stackLayout_->setContentsMargins(0, 0, 0, 0);
    stackLayout_->setSpacing(0);
    layout->addWidget(stack_);
    // Under the stack: add a fill or a stroke; move or remove the picked one.
    auto* buttons = new QWidget(this);
    auto* buttonRow = new QHBoxLayout(buttons);
    buttonRow->setContentsMargins(token("size.layersPanel.headerPaddingLeft") - 6, 2, token("size.layersPanel.headerPaddingRight"), 6);
    buttonRow->setSpacing(2);
    const auto headerButton = [&](const QString& name, const QString& text, const QString& tip) {
        auto* button = new QToolButton(buttons);
        button->setObjectName(name);
        button->setText(text);
        button->setToolTip(tip);
        button->setAccessibleName(tip);
        button->setFocusPolicy(Qt::NoFocus);
        button->setAutoRaise(true);
        buttonRow->addWidget(button);
        return button;
    };
    addFill_ = headerButton(QStringLiteral("AppearanceAddFill"), tr("+ Fill"), tr("Add a fill"));
    addStroke_ = headerButton(QStringLiteral("AppearanceAddStroke"), tr("+ Stroke"), tr("Add a stroke"));
    buttonRow->addStretch(1);
    raise_ = headerButton(QStringLiteral("AppearanceRaise"), QStringLiteral("↑"), tr("Move up"));
    lower_ = headerButton(QStringLiteral("AppearanceLower"), QStringLiteral("↓"), tr("Move down"));
    remove_ = headerButton(QStringLiteral("AppearanceRemove"), QString(), tr("Remove"));
    remove_->setIcon(Icons::get(Icon::Delete));
    connect(&Theme::instance(), &Theme::changed, remove_, [this] { remove_->setIcon(Icons::get(Icon::Delete)); });
    layout->addWidget(buttons);
    layout->addWidget(divider(this));

    // The picked entry's editor.
    editor_ = new QWidget(this);
    auto* form = new QVBoxLayout(editor_);
    const int pad = token("size.layersPanel.controlsPadding");
    form->setContentsMargins(pad, pad, pad, pad);
    form->setSpacing(token("size.layersPanel.controlsSpacing"));
    kind_ = new SegmentedControl({tr("None"), tr("Color"), tr("Linear"), tr("Radial")}, editor_);
    kind_->setObjectName(QStringLiteral("AppearanceKind"));
    form->addWidget(kind_);
    solidRow_ = new QWidget(editor_);
    {
        auto* row = new QHBoxLayout(solidRow_);
        row->setContentsMargins(0, 0, 0, 0);
        row->addWidget(new QLabel(tr("Color"), solidRow_));
        color_ = colorButton(solidRow_, QStringLiteral("AppearanceColor"), tr("Color"));
        row->addWidget(color_);
        row->addStretch(1);
    }
    form->addWidget(solidRow_);
    gradientRow_ = new QWidget(editor_);
    {
        auto* row = new QHBoxLayout(gradientRow_);
        row->setContentsMargins(0, 0, 0, 0);
        row->addWidget(new QLabel(tr("From"), gradientRow_));
        startColor_ = colorButton(gradientRow_, QStringLiteral("AppearanceStartColor"), tr("Start color"));
        row->addWidget(startColor_);
        row->addWidget(new QLabel(tr("To"), gradientRow_));
        endColor_ = colorButton(gradientRow_, QStringLiteral("AppearanceEndColor"), tr("End color"));
        row->addWidget(endColor_);
        angle_ = new NumberControl(tr("Angle"), -180, 180, false, QStringLiteral("°"), gradientRow_);
        angle_->setObjectName(QStringLiteral("AppearanceAngle"));
        row->addWidget(angle_);
        row->addStretch(1);
    }
    form->addWidget(gradientRow_);
    opacity_ = new NumberControl(tr("Opacity"), 0, 100, true, QStringLiteral("%"), editor_);
    opacity_->setObjectName(QStringLiteral("AppearanceOpacity"));
    form->addWidget(opacity_);
    strokeBox_ = new QWidget(editor_);
    {
        auto* box = new QVBoxLayout(strokeBox_);
        box->setContentsMargins(0, 0, 0, 0);
        box->setSpacing(token("size.layersPanel.controlsSpacing"));
        width_ = new NumberControl(tr("Width"), 0, 1000, true, QStringLiteral("px"), strokeBox_);
        width_->setObjectName(QStringLiteral("AppearanceStrokeWidth"));
        width_->setSliderMaximum(50);
        box->addWidget(width_);
        auto* row = new QHBoxLayout;
        align_ = combo(strokeBox_, QStringLiteral("AppearanceAlign"), {tr("Center"), tr("Inside"), tr("Outside")}, tr("Where the stroke sits on the path"));
        dash_ = combo(strokeBox_, QStringLiteral("AppearanceDash"), {tr("Solid"), tr("Dashed"), tr("Dotted")}, tr("Dashes along the stroke"));
        row->addWidget(align_);
        row->addWidget(dash_);
        box->addLayout(row);
        auto* ends = new QHBoxLayout;
        cap_ = combo(strokeBox_, QStringLiteral("AppearanceCap"), {tr("Butt Cap"), tr("Round Cap"), tr("Square Cap")}, tr("How open ends finish"));
        join_ = combo(strokeBox_, QStringLiteral("AppearanceJoin"), {tr("Miter Join"), tr("Round Join"), tr("Bevel Join")}, tr("How corners are drawn"));
        ends->addWidget(cap_);
        ends->addWidget(join_);
        box->addLayout(ends);
        QStringList profiles;
        for (const auto& [name, points] : widthProfiles()) profiles << tr(name.toUtf8().constData());
        profile_ = combo(strokeBox_, QStringLiteral("AppearanceProfile"), profiles, tr("How the stroke's width changes along the path"));
        box->addWidget(profile_);
    }
    form->addWidget(strokeBox_);
    layout->addWidget(editor_);

    // The stack's buttons.
    connect(addFill_, &QToolButton::clicked, this, [this] {
        int added = 0;
        restyle([&](VectorStyle& style) {
            style.fills.append(solidPaint(session_->foregroundColor()));
            added = int(style.fills.size()) - 1;
        });
        editEntry(true, added);
    });
    connect(addStroke_, &QToolButton::clicked, this, [this] {
        int added = 0;
        restyle([&](VectorStyle& style) {
            VectorStroke stroke;
            stroke.paint = solidPaint(Qt::black);
            style.strokes.append(stroke);
            added = int(style.strokes.size()) - 1;
        });
        editEntry(false, added);
    });
    connect(remove_, &QToolButton::clicked, this, [this] {
        restyle([&](VectorStyle& style) {
            if (fill_ && index_ < style.fills.size()) style.fills.removeAt(index_);
            if (!fill_ && index_ < style.strokes.size()) style.strokes.removeAt(index_);
        });
        const VectorStyle style = session_->displayedVectorStyle();
        if (fill_ && style.fills.isEmpty() && !style.strokes.isEmpty()) editEntry(false, int(style.strokes.size()) - 1);
        else if (!fill_ && style.strokes.isEmpty() && !style.fills.isEmpty()) editEntry(true, int(style.fills.size()) - 1);
        else editEntry(fill_, std::max(0, index_ - 1));
    });
    const auto move = [this](int by) {
        int to = index_ + by;
        bool moved = false;
        restyle([&](VectorStyle& style) {
            const int count = int(fill_ ? style.fills.size() : style.strokes.size());
            if (to < 0 || to >= count) return;
            if (fill_) style.fills.swapItemsAt(index_, to);
            else style.strokes.swapItemsAt(index_, to);
            moved = true;
        });
        if (moved) editEntry(fill_, to);
    };
    // Up is toward the top of the stack: later in the list.
    connect(raise_, &QToolButton::clicked, this, [move] { move(1); });
    connect(lower_, &QToolButton::clicked, this, [move] { move(-1); });

    // The editor.
    connect(kind_, &SegmentedControl::picked, this, [this](int index) {
        restyle([&](VectorStyle&, VectorPaint& paint) {
            const PaintKind kind = PaintKind(index);
            if ((kind == PaintKind::Linear || kind == PaintKind::Radial) && paint.stops.size() < 2) {
                const QColor start = paint.kind == PaintKind::None ? session_->foregroundColor() : paint.color;
                paint.stops = {{0, start}, {1, session_->backgroundColor()}};
            }
            if (kind == PaintKind::Radial && paint.kind != PaintKind::Radial) paint.from = {0.5, 0.5}, paint.to = {1, 0.5};
            if (kind == PaintKind::Linear && paint.kind != PaintKind::Linear) paint.from = {0, 0.5}, paint.to = {1, 0.5};
            paint.kind = kind;
        });
    });
    connect(color_, &QToolButton::clicked, this, [this] { session_->openVectorColorPicker(fill_, index_); });
    connect(startColor_, &QToolButton::clicked, this, [this] { session_->openVectorColorPicker(fill_, index_, 0); });
    connect(endColor_, &QToolButton::clicked, this, [this] {
        const VectorStyle style = session_->displayedVectorStyle();
        const VectorPaint& paint = fill_ ? style.fills.value(index_) : style.strokes.value(index_).paint;
        session_->openVectorColorPicker(fill_, index_, std::max(0, int(paint.stops.size()) - 1));
    });
    connect(angle_, &NumberControl::valueEdited, this, [this](int degrees) {
        restyle([&](VectorStyle&, VectorPaint& paint) {
            const double radians = degrees * M_PI / 180;
            const QPointF direction(std::cos(radians) / 2, std::sin(radians) / 2);
            if (paint.kind == PaintKind::Radial) paint.to = paint.from + direction;
            else paint.from = QPointF(0.5, 0.5) - direction, paint.to = QPointF(0.5, 0.5) + direction;
        });
    });
    connect(opacity_, &NumberControl::valueEdited, this, [this](int percent) {
        restyle([&](VectorStyle&, VectorPaint& paint) { paint.opacity = percent / 100.0; });
    });
    connect(width_, &NumberControl::valueEdited, this, [this](int value) {
        restyle([&](VectorStyle& style) {
            if (!fill_ && index_ < style.strokes.size()) style.strokes[index_].width = value;
        });
    });
    const auto strokeCombo = [this](QComboBox* box, auto apply) {
        connect(box, qOverload<int>(&QComboBox::activated), this, [this, apply](int index) {
            restyle([&](VectorStyle& style) {
                if (!fill_ && index_ < style.strokes.size()) apply(style.strokes[index_], index);
            });
        });
    };
    strokeCombo(align_, [](VectorStroke& stroke, int index) { stroke.align = StrokeAlign(index); });
    strokeCombo(cap_, [](VectorStroke& stroke, int index) { stroke.cap = index == 1 ? Qt::RoundCap : index == 2 ? Qt::SquareCap : Qt::FlatCap; });
    strokeCombo(join_, [](VectorStroke& stroke, int index) { stroke.join = index == 1 ? Qt::RoundJoin : index == 2 ? Qt::BevelJoin : Qt::MiterJoin; });
    strokeCombo(dash_, [](VectorStroke& stroke, int index) {
        stroke.dashes = index == 1 ? QList<double>{3, 2} : index == 2 ? QList<double>{0.01, 2} : QList<double>{};
        if (index == 2) stroke.cap = Qt::RoundCap;
    });
    strokeCombo(profile_, [](VectorStroke& stroke, int index) {
        const auto profiles = widthProfiles();
        if (index < profiles.size()) stroke.profile = profiles[index].second;
    });
    for (NumberControl* control : {angle_, opacity_, width_}) {
        connect(control, &NumberControl::dragStarted, this, [this] { session_->beginVectorStyleEdit(); });
        connect(control, &NumberControl::dragFinished, this, [this] { session_->finishVectorStyleEdit(); });
    }

    for (auto signal : {&EditorSession::vectorChanged, &EditorSession::documentChanged, &EditorSession::activeLayerChanged,
                        &EditorSession::colorPickerChanged})
        connect(session_, signal, this, &AppearancePanel::sync);
    connect(&Theme::instance(), &Theme::changed, this, [this] {
        shownSignature_.clear();
        sync();
    });
    sync();
}

template <typename Change> void AppearancePanel::restyle(Change&& change) {
    VectorStyle style = session_->displayedVectorStyle();
    if constexpr (std::is_invocable_v<Change, VectorStyle&, VectorPaint&>) {
        const int count = int(fill_ ? style.fills.size() : style.strokes.size());
        if (index_ < 0 || index_ >= count) return;
        change(style, fill_ ? style.fills[index_] : style.strokes[index_].paint);
    } else {
        change(style);
    }
    session_->setDisplayedVectorStyle(style);
}

void AppearancePanel::editEntry(bool fill, int index) {
    fill_ = fill;
    index_ = index;
    shownSignature_.clear();
    sync();
}

void AppearancePanel::sync() {
    const VectorStyle style = session_->displayedVectorStyle();
    const Layer* layer = session_->vectorStyleLayer();
    subject_->setText(layer ? layer->name : tr("The next path drawn"));
    // Keep the picked entry within the stack.
    const int count = int(fill_ ? style.fills.size() : style.strokes.size());
    if (index_ >= count) {
        if (count > 0) index_ = count - 1;
        else if (fill_ && !style.strokes.isEmpty()) fill_ = false, index_ = int(style.strokes.size()) - 1;
        else if (!fill_ && !style.fills.isEmpty()) fill_ = true, index_ = int(style.fills.size()) - 1;
        else index_ = 0;
    }
    const QString signature = QString::fromUtf8(QJsonDocument(style.toJson()).toJson(QJsonDocument::Compact)) +
                              QStringLiteral("|%1|%2").arg(fill_).arg(index_);
    if (signature != shownSignature_) {
        shownSignature_ = signature;
        rebuildStack();
    }
    syncEditor();
    setEnabled(session_->document().has_value());
}

void AppearancePanel::rebuildStack() {
    while (QLayoutItem* item = stackLayout_->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    const VectorStyle style = session_->displayedVectorStyle();
    const auto addRow = [&](bool fill, int index) {
        const VectorPaint& paint = fill ? style.fills[index] : style.strokes[index].paint;
        const QString title = fill ? tr("Fill") : tr("Stroke");
        const QString detail = fill ? describe(paint) : tr("%1 px · %2").arg(style.strokes[index].width).arg(describe(paint));
        auto* row = new EntryRow(title, detail, paint, fill == fill_ && index == index_, stack_);
        row->setObjectName(fill ? QStringLiteral("AppearanceFill%1").arg(index) : QStringLiteral("AppearanceStroke%1").arg(index));
        row->picked = [this, fill, index] { editEntry(fill, index); };
        connect(row->visible, &QCheckBox::toggled, this, [this, fill, index](bool on) {
            restyle([&](VectorStyle& s) {
                VectorPaint* paint = fill ? (index < s.fills.size() ? &s.fills[index] : nullptr)
                                          : (index < s.strokes.size() ? &s.strokes[index].paint : nullptr);
                if (!paint) return;
                if (!on) paint->kind = PaintKind::None;
                else paint->kind = paint->stops.size() >= 2 && paint->kind != PaintKind::None ? paint->kind : PaintKind::Solid;
            });
        });
        connect(row->swatch, &QToolButton::clicked, this, [this, fill, index] {
            editEntry(fill, index);
            session_->openVectorColorPicker(fill, index);
        });
        stackLayout_->addWidget(row);
        row->show();
    };
    // Strokes over fills, the top of each list first.
    for (int i = int(style.strokes.size()) - 1; i >= 0; --i) addRow(false, i);
    for (int i = int(style.fills.size()) - 1; i >= 0; --i) addRow(true, i);
    if (style.fills.isEmpty() && style.strokes.isEmpty()) {
        auto* empty = new QLabel(tr("No fill or stroke"), stack_);
        empty->setObjectName(QStringLiteral("CaptionLabel"));
        empty->setContentsMargins(token("size.layersPanel.headerPaddingLeft"), 4, 0, 8);
        stackLayout_->addWidget(empty);
        empty->show();
    }
}

void AppearancePanel::syncEditor() {
    const VectorStyle style = session_->displayedVectorStyle();
    const int count = int(fill_ ? style.fills.size() : style.strokes.size());
    const bool has = index_ >= 0 && index_ < count;
    editor_->setVisible(has);
    remove_->setEnabled(has);
    raise_->setEnabled(has && index_ + 1 < count);
    lower_->setEnabled(has && index_ > 0);
    if (!has) return;
    const VectorPaint paint = fill_ ? style.fills[index_] : style.strokes[index_].paint;
    kind_->setCurrent(int(paint.kind));
    const bool gradient = paint.kind == PaintKind::Linear || paint.kind == PaintKind::Radial;
    solidRow_->setVisible(paint.kind == PaintKind::Solid);
    gradientRow_->setVisible(gradient);
    opacity_->setVisible(paint.kind != PaintKind::None);
    showPaint(color_, solidPaint(paint.color));
    if (gradient && paint.stops.size() >= 2) {
        showPaint(startColor_, solidPaint(paint.stops.first().second));
        showPaint(endColor_, solidPaint(paint.stops.last().second));
        const QPointF direction = paint.to - paint.from;
        angle_->setValue(int(std::lround(std::atan2(direction.y(), direction.x()) * 180 / M_PI)));
    }
    opacity_->setValue(int(std::lround(paint.opacity * 100)));
    strokeBox_->setVisible(!fill_);
    if (!fill_) {
        const VectorStroke& stroke = style.strokes[index_];
        width_->setValue(int(std::lround(stroke.width)));
        align_->setCurrentIndex(int(stroke.align));
        cap_->setCurrentIndex(stroke.cap == Qt::RoundCap ? 1 : stroke.cap == Qt::SquareCap ? 2 : 0);
        join_->setCurrentIndex(stroke.join == Qt::RoundJoin ? 1 : stroke.join == Qt::BevelJoin ? 2 : 0);
        dash_->setCurrentIndex(stroke.dashes.isEmpty() ? 0 : stroke.dashes.first() < 0.1 ? 2 : 1);
        // A profile from the list, or "Custom" for one drawn with pen pressure.
        const auto profiles = widthProfiles();
        int match = -1;
        for (int i = 0; i < profiles.size(); ++i)
            if (profiles[i].second == stroke.profile || (i == 0 && stroke.profile.isEmpty())) match = i;
        while (profile_->count() > profiles.size()) profile_->removeItem(profile_->count() - 1);
        if (match < 0) {
            profile_->addItem(tr("Custom"));
            match = profile_->count() - 1;
        }
        profile_->setCurrentIndex(match);
    }
}

} // namespace pe
