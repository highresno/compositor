#pragma once

#include "document/EditorSession.h"
#include "document/LayerEffects.h"

#include <QDialog>
#include <QList>
#include <functional>

class QVBoxLayout;

namespace pe {

class AdjustmentSlider;

// One effect's controls (EffectsSheet.swift, from Compositor, MIT), bound to the layer that opened it. Changes preview
// on the canvas; OK keeps them, Cancel puts the effect back as it was.
class EffectsPanel : public QDialog {
    Q_OBJECT
public:
    EffectsPanel(EditorSession* session, QWidget* parent = nullptr);
    LayerEffectKind kind() const { return kind_; }
    // The layer and effect this panel edits.
    EditorSession::EffectRef effect() const { return effect_; }

public slots:
    void accept() override;
    void reject() override;

private:
    void sync();
    AdjustmentSlider* slider(QVBoxLayout* layout, const QString& title, double low, double high, double fieldHigh, const QString& unit,
                             const std::function<double&(LayerEffects&)>& field, double scale = 1);

    EditorSession* session_;
    EditorSession::EffectRef effect_;
    LayerEffectKind kind_;
    bool syncing_ = false;
    QList<std::function<void(const LayerEffects&)>> syncs_;
    QList<AdjustmentSlider*> sliders_;
};

} // namespace pe
