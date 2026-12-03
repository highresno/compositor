#pragma once

#include "document/CameraRaw.h"

#include <QWidget>
#include <functional>

class QVBoxLayout;
class QLabel;
class QToolButton;

namespace pe {

class EditorSession;
class AdjustmentSlider;

// Camera Raw Filter's adjustment column (CameraRawControls.swift and the CameraRaw*Controls.swift views, from Compositor,
// MIT): the histogram, then Light, Color, Color Grading, Effects, Curve, Color Mixer, Detail, Optics, Geometry and
// Calibration, each a section that folds away, with an eye to hide it in the preview and a button to reset it.
class CameraRawPanel : public QWidget {
    Q_OBJECT
public:
    explicit CameraRawPanel(EditorSession* session, QWidget* parent = nullptr);
    // Opens or folds a section (Light, Color and Color Grading start open).
    void setExpanded(CameraRawGroup group, bool expanded);
    bool isExpanded(CameraRawGroup group) const;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    using Field = std::function<double&(CameraRawSettings&)>;
    void sync();
    void update(const std::function<void(CameraRawSettings&)>& change);
    void view(const std::function<void(CameraRawView&)>& change);
    const CameraRawSettings& raw() const;
    const CameraRawView& state() const;
    QWidget* section(CameraRawGroup group, QVBoxLayout* into);
    AdjustmentSlider* slider(QVBoxLayout* layout, const QString& title, double minimum, double maximum, int decimals, Field field,
                             double reset, const QString& tip, std::optional<CameraRawClipping> clipping = std::nullopt,
                             bool sharpenMask = false);
    QLabel* heading(QVBoxLayout* layout, const QString& text);
    void buildScope(QVBoxLayout* layout);
    void buildLight(QVBoxLayout* layout);
    void buildColor(QVBoxLayout* layout);
    void buildGrading(QVBoxLayout* layout);
    void buildEffects(QVBoxLayout* layout);
    void buildCurve(QVBoxLayout* layout);
    void buildMixer(QVBoxLayout* layout);
    void buildDetail(QVBoxLayout* layout);
    void buildOptics(QVBoxLayout* layout);
    void buildGeometry(QVBoxLayout* layout);
    void buildCalibration(QVBoxLayout* layout);

    EditorSession* session_;
    bool syncing_ = false;
    std::array<QWidget*, cameraRawGroupCount> bodies_{};
    QList<std::function<void(const CameraRawSettings&, const CameraRawView&)>> syncs_;
    QList<AdjustmentSlider*> sliders_;
};

} // namespace pe
