#pragma once

#include <QIcon>

#include "document/Adjustments.h"

#include <QWidget>
#include <optional>

class QLabel;
class QLineEdit;

namespace pe {

class ScrubLabel;

// The original's Camera Raw slider (CameraRawSlider.swift, AppSlider.swift SliderTrackView): a capsule track, plain with
// the accent up to the knob or colored end to end, and a rounded knob. A double-click on the knob resets it.
// The eyedropper: plain (0), with a plus for Add (1) or a minus for Remove (2), as HueSampleMode orders them.
QIcon eyedropperIcon(int badge);

class TrackSlider : public QWidget {
    Q_OBJECT
public:
    enum class Track { Plain, Chroma, Spectrum, Saturation, Luminance, Opposing };
    explicit TrackSlider(QWidget* parent = nullptr);
    void setRange(double minimum, double maximum);
    void setValue(double value); // Shown without signalling.
    double value() const { return value_; }
    void setTrack(Track track, double hue = 0, QColor from = {}, QColor to = {});
    QList<QColor> trackColors() const; // Left to right; empty for a plain track.
    QSize sizeHint() const override;
    double fraction() const;

signals:
    void moved(double value);
    void resetRequested();

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;

private:
    double knobCenter() const;
    void moveTo(double x);
    double minimum_ = 0, maximum_ = 1, value_ = 0;
    Track track_ = Track::Plain;
    double hue_ = 0;
    QColor from_, to_;
    std::optional<double> grab_;
};

// A setting's row in an adjustment dialog (FilterSheet.swift control): a scrubbable title, the slider and an exact field
// with its unit. Logarithmic sliders give the small values most of the travel.
class AdjustmentSlider : public QWidget {
    Q_OBJECT
public:
    AdjustmentSlider(const QString& title, double minimum, double maximum, int decimals, const QString& unit, bool logarithmic,
                     QWidget* parent = nullptr);
    void setValue(double value);
    double value() const { return value_; }
    void setLabelWidth(int width);
    int labelHint() const;
    void setRange(double minimum, double maximum);
    // A shorter reach for the slider than the field takes: a typed larger value stays, the thumb pinned at the end.
    void setSliderRange(double minimum, double maximum);
    void setDefault(std::optional<double> value) { default_ = value; } // What a double-click puts back.
    TrackSlider* slider() const { return slider_; }
    QLineEdit* field() const { return field_; }

signals:
    void edited(double value);

private:
    void apply(double value);
    double minimum_, maximum_, value_ = 0;
    int decimals_;
    bool logarithmic_;
    std::optional<double> default_;
    double scrubRest_ = 0;
    ScrubLabel* title_ = nullptr;
    TrackSlider* slider_ = nullptr;
    QLineEdit* field_ = nullptr;
};

// Levels' histogram for one channel with the input black, gamma and white handles below it (LevelsSheet.swift).
class LevelsInputGraph : public QWidget {
    Q_OBJECT
public:
    explicit LevelsInputGraph(QWidget* parent = nullptr);
    void set(const std::array<double, 256>& bins, LevelsChannel channel, const LevelRange& range);
    QSize sizeHint() const override;
    std::array<double, 3> handlePositions() const; // Black, gamma, white, in 0–255.

signals:
    void rangeEdited(const LevelRange& range);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private:
    void drag(double x);
    std::array<double, 256> bins_{};
    LevelsChannel channel_ = LevelsChannel::RGB;
    LevelRange range_;
    int dragging_ = -1;
};

// Levels' output: black to white, with the output black and white handles.
class LevelsOutputBar : public QWidget {
    Q_OBJECT
public:
    explicit LevelsOutputBar(QWidget* parent = nullptr);
    void set(const LevelRange& range);
    QSize sizeHint() const override;

signals:
    void rangeEdited(const LevelRange& range);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private:
    void drag(double x);
    LevelRange range_;
    int dragging_ = -1;
};

// The Curves graph (CurvesControls.swift): a click adds a point, a drag moves one; color channels tint the graph from
// their color to its opposite, and on RGB the changed color curves show behind.
class CurvesGraph : public QWidget {
    Q_OBJECT
public:
    explicit CurvesGraph(QWidget* parent = nullptr);
    void setSettings(const CurvesSettings& settings);
    const CurvesSettings& settings() const { return settings_; }
    std::optional<int> selected() const { return selected_; }
    void setSelected(std::optional<int> index);
    QSize sizeHint() const override;
    QPointF position(const CurvePoint& point) const;

signals:
    void edited(const CurvesSettings& settings);
    void selectionChanged();

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private:
    void drag(QPointF at);
    CurvesSettings settings_;
    std::optional<int> selected_;
    std::optional<int> dragging_;
};

// Hue/Saturation's two spectrum bars with the selected range's band between them (SpectrumEditor).
class SpectrumEditor : public QWidget {
    Q_OBJECT
public:
    explicit SpectrumEditor(QWidget* parent = nullptr);
    void setSettings(const HueSaturationSettings& settings);
    QSize sizeHint() const override;
    QRect handlesRect() const;

signals:
    void bandEdited(const HueBand& band);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private:
    void drag(double x);
    HueSaturationSettings settings_;
    std::optional<int> dragging_;
};

// Gradient Map's gradient from the darkest tone's color to the lightest's.
class GradientBar : public QWidget {
public:
    explicit GradientBar(QWidget* parent = nullptr);
    void setColors(const QColor& from, const QColor& to);
    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    QColor from_ = Qt::black, to_ = Qt::white;
};

} // namespace pe
