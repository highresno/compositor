#pragma once

#include "document/Adjustments.h"

#include <QDialog>

class QBoxLayout;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QToolButton;
class QVBoxLayout;

namespace pe {

class AdjustmentSlider;
class CurvesGraph;
class EditorSession;
class GradientBar;
class LevelsInputGraph;
class LevelsOutputBar;
class SegmentedControl;
class SpectrumEditor;

// The open adjustment's panel (LevelsSheet.swift, HueSaturationSheet.swift, FilterSheet.swift with CurvesControls.swift):
// beside the canvas without blocking it, so the eyedroppers can sample it. Every change previews at once; Cancel (or
// closing it) leaves the layer as it was, OK applies. It closes itself when the session's adjustment ends.
class AdjustmentPanel : public QDialog {
    Q_OBJECT
public:
    AdjustmentPanel(EditorSession* session, QWidget* parent = nullptr);
    AdjustmentKind kind() const { return kind_; }

    void accept() override;
    void reject() override;

private:
    void buildLevels();
    void buildCurves();
    void buildHueSaturation();
    void buildFilter();
    void buildDither();
    void buildScanlines();
    void buildLensEffects();
    void buildRimLight();
    void buildVolumetricLight();
    void buildRemoveBackground();
    QToolButton* addSwatch(QBoxLayout* row, const QString& name, const QString& tip, std::function<QColor(const AdjustmentSettings&)> get,
                           std::function<void(AdjustmentSettings&, QColor)> set);
    // A row of a title and a segmented choice, which the panel can show or hide whole.
    QWidget* addSegments(const QString& title, const QStringList& choices, const QString& tip, std::function<void(AdjustmentSettings&, int)> set,
                         SegmentedControl** control);
    QComboBox* addChoice(const QString& title, const QStringList& choices, const QList<int>& separatorsBefore = {});
    QWidget* addColorPair();
    SegmentedControl* addShape(const QString& tip, std::function<void(AdjustmentSettings&, bool)> set);
    void addFooter();
    AdjustmentSlider* addSlider(QVBoxLayout* layout, const QString& title, double minimum, double maximum, int decimals,
                                const QString& unit, bool logarithmic, std::function<double&(AdjustmentSettings&)> field);
    void sync();
    void update(const std::function<void(AdjustmentSettings&)>& change);
    AdjustmentSettings settings() const;
    void alignLabels();

    EditorSession* session_;
    AdjustmentKind kind_;
    bool syncing_ = false;
    QVBoxLayout* body_ = nullptr;
    QList<std::function<void(const AdjustmentSettings&)>> syncs_; // Each control's way of showing the settings.
    QList<AdjustmentSlider*> sliders_;

    QCheckBox* preview_ = nullptr;
    QLabel* selectionNote_ = nullptr;
    QPushButton* ok_ = nullptr;
};

} // namespace pe
