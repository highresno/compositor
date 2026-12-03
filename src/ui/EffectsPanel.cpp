#include "ui/EffectsPanel.h"

#include "document/EditorSession.h"
#include "theme/Theme.h"
#include "ui/AdjustmentControls.h"
#include "ui/Controls.h"

#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QToolButton>
#include <QVBoxLayout>

namespace pe {

namespace {

int token(const char* key) { return Theme::size(QString::fromLatin1(key)); }

QFrame* divider(QWidget* parent) {
    auto* line = new QFrame(parent);
    line->setObjectName(QStringLiteral("Divider"));
    line->setFixedHeight(1);
    return line;
}

} // namespace

EffectsPanel::EffectsPanel(EditorSession* session, QWidget* parent)
    : QDialog(parent), session_(session),
      effect_(session->effectsEditing().value_or(EditorSession::EffectRef{QUuid(), LayerEffectKind::Stroke})), kind_(effect_.kind) {
    setObjectName(QStringLiteral("EffectsPanel"));
    setAttribute(Qt::WA_DeleteOnClose);
    setModal(false);
    setWindowFlag(Qt::Tool);
    setWindowTitle(layerEffectName(kind_));
    auto* layout = new QVBoxLayout(this);
    const int padding = token("size.effects.padding");
    layout->setContentsMargins(padding, padding, padding, padding);
    layout->setSpacing(token("size.adjust.spacing"));

    // The effect's name, and its color in the app's own picker.
    auto* header = new QHBoxLayout;
    auto* title = new QLabel(layerEffectName(kind_), this);
    title->setObjectName(QStringLiteral("EffectsTitle"));
    QFont font = title->font();
    font.setBold(true);
    title->setFont(font);
    header->addWidget(title);
    header->addStretch(1);
    auto* swatch = new QToolButton(this);
    swatch->setObjectName(QStringLiteral("EffectsSwatch"));
    swatch->setFixedSize(token("size.effects.swatch"), token("size.effects.swatch") - 6);
    swatch->setToolTip(tr("%1 color").arg(layerEffectName(kind_)));
    swatch->setAccessibleName(tr("%1 color").arg(layerEffectName(kind_)));
    header->addWidget(swatch);
    layout->addLayout(header);
    connect(swatch, &QToolButton::clicked, this, [this] { session_->openEffectColorPicker(kind_); });
    syncs_.append([this, swatch](const LayerEffects& effects) {
        // While the picker is open on it, the swatch shows the color being picked.
        QColor color = effects.color(kind_).value_or(Qt::black);
        if (session_->colorPicker() && session_->effectsEditing()) color = session_->colorPicker()->color();
        swatch->setStyleSheet(
            QStringLiteral("QToolButton#EffectsSwatch { background: %1; border: 1px solid rgba(128, 128, 128, 0.5); border-radius: 4px; }")
                .arg(color.name()));
    });

    switch (kind_) {
    case LayerEffectKind::Stroke: {
        slider(layout, tr("Size"), 0, 20, StrokeEffect::maxSize, QStringLiteral("px"), [](LayerEffects& e) -> double& { return e.stroke->size; });
        slider(layout, tr("Opacity"), 0, 100, 100, QStringLiteral("%"), [](LayerEffects& e) -> double& { return e.stroke->opacity; }, 100);
        auto* row = new QHBoxLayout;
        auto* label = new QLabel(tr("Position"), this);
        label->setFixedWidth(token("size.effects.label"));
        row->addWidget(label);
        auto* position = new SegmentedControl({tr("Outside"), tr("Inside")}, this);
        position->setObjectName(QStringLiteral("EffectsStrokePosition"));
        row->addWidget(position);
        row->addStretch(1);
        layout->addLayout(row);
        connect(position, &SegmentedControl::picked, this, [this](int index) {
            if (!syncing_) session_->changeEffects([index](LayerEffects& e) { e.stroke->inside = index == 1; });
        });
        syncs_.append([position](const LayerEffects& e) {
            if (e.stroke) position->setCurrent(e.stroke->inside ? 1 : 0);
        });
        break;
    }
    case LayerEffectKind::Shadow:
    case LayerEffectKind::InnerShadow: {
        const bool inner = kind_ == LayerEffectKind::InnerShadow;
        const auto shadow = [inner](LayerEffects& e) -> ShadowEffect& { return inner ? *e.innerShadow : *e.shadow; };
        slider(layout, tr("Opacity"), 0, 100, 100, QStringLiteral("%"), [shadow](LayerEffects& e) -> double& { return shadow(e).opacity; }, 100);
        slider(layout, tr("Angle"), -180, 180, 180, QStringLiteral("°"), [shadow](LayerEffects& e) -> double& { return shadow(e).angle; });
        slider(layout, tr("Distance"), 0, inner ? 50 : 100, 5000, QStringLiteral("px"),
               [shadow](LayerEffects& e) -> double& { return shadow(e).distance; });
        slider(layout, tr("Blur"), 0, 100, 500, QStringLiteral("px"), [shadow](LayerEffects& e) -> double& { return shadow(e).blur; });
        break;
    }
    case LayerEffectKind::ColorOverlay:
        slider(layout, tr("Opacity"), 0, 100, 100, QStringLiteral("%"), [](LayerEffects& e) -> double& { return e.colorOverlay->opacity; }, 100);
        break;
    case LayerEffectKind::OuterGlow:
    case LayerEffectKind::InnerGlow: {
        const bool inner = kind_ == LayerEffectKind::InnerGlow;
        const auto glow = [inner](LayerEffects& e) -> GlowEffect& { return inner ? *e.innerGlow : *e.outerGlow; };
        slider(layout, tr("Size"), 0, 100, 500, QStringLiteral("px"), [glow](LayerEffects& e) -> double& { return glow(e).size; });
        slider(layout, tr("Opacity"), 0, 100, 100, QStringLiteral("%"), [glow](LayerEffects& e) -> double& { return glow(e).opacity; }, 100);
        break;
    }
    }
    for (AdjustmentSlider* s : sliders_) s->setLabelWidth(token("size.effects.label"));

    layout->addWidget(divider(this));
    auto* buttons = new QHBoxLayout;
    auto* cancel = new QPushButton(tr("Cancel"), this);
    cancel->setObjectName(QStringLiteral("EffectsCancel"));
    auto* ok = new QPushButton(tr("OK"), this);
    ok->setObjectName(QStringLiteral("PrimaryButton"));
    ok->setDefault(true);
    buttons->addWidget(cancel);
    buttons->addStretch(1);
    buttons->addWidget(ok);
    layout->addLayout(buttons);
    connect(cancel, &QPushButton::clicked, this, &EffectsPanel::reject);
    connect(ok, &QPushButton::clicked, this, &EffectsPanel::accept);
    setFixedWidth(token("size.effects.width"));

    connect(session_, &EditorSession::documentChanged, this, &EffectsPanel::sync);
    connect(session_, &EditorSession::colorPickerChanged, this, &EffectsPanel::sync);
    connect(session_, &EditorSession::effectsChanged, this, [this] {
        // Finished elsewhere (another layer's effect opened, the effect removed, undo): nothing left to edit here.
        if (session_->effectsEditing() != effect_) {
            QDialog::reject();
            return;
        }
        sync();
    });
    sync();
}

AdjustmentSlider* EffectsPanel::slider(QVBoxLayout* layout, const QString& title, double low, double high, double fieldHigh,
                                       const QString& unit, const std::function<double&(LayerEffects&)>& field, double scale) {
    auto* s = new AdjustmentSlider(title, low, fieldHigh, 0, unit, false, this);
    s->setSliderRange(low, high);
    s->setAccessibleName(title);
    // A slider drag is one undo step.
    connect(s, &AdjustmentSlider::edited, this, [this, field, scale](double value) {
        if (syncing_) return;
        session_->changeEffects([&](LayerEffects& e) { field(e) = value / scale; });
    });
    syncs_.append([s, field, scale](const LayerEffects& effects) {
        LayerEffects copy = effects;
        s->setValue(std::round(field(copy) * scale));
    });
    sliders_.append(s);
    layout->addWidget(s);
    return s;
}

void EffectsPanel::sync() {
    const LayerEffects effects = session_->editingEffects();
    if (!effects.contains(kind_)) return;
    syncing_ = true;
    for (const auto& show : syncs_) show(effects);
    syncing_ = false;
}

// Only while the session still edits this panel's effect: another may have opened since.
void EffectsPanel::accept() {
    if (session_->effectsEditing() == effect_) session_->finishEffectsEditing(true);
    QDialog::accept();
}

void EffectsPanel::reject() {
    if (session_->effectsEditing() == effect_) session_->finishEffectsEditing(false);
    QDialog::reject();
}

} // namespace pe
