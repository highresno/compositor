#pragma once

#include <QColor>
#include <QWidget>
#include <optional>

class QLabel;
class QLineEdit;
class QPushButton;

namespace pe {

// "New canvas", shown in the middle of the window when no project is open (NewCanvasSheet.swift): width and
// height in a unit, background, unit and DPI as pills that step on click, presets behind the dots, and buttons
// to open a project, import or create.
class NewCanvasPanel : public QWidget {
    Q_OBJECT
public:
    enum class Unit { Pixels, Inches, Centimeters, Millimeters };
    enum class Background { Transparent, White, Black };

    explicit NewCanvasPanel(QWidget* parent = nullptr);

    // Whole pixels for `text` in `unit` at `resolution`, or empty when it isn't a size a canvas can have.
    static std::optional<int> pixels(const QString& text, Unit unit, double resolution);
    static QString text(int pixels, Unit unit, double resolution);

    void focusWidth();

signals:
    void createRequested(int width, int height, double resolution, std::optional<QColor> background);
    void openRequested();
    void importRequested();

private:
    void setPixels(int width, int height);
    void refresh();
    QPushButton* pill(const QString& tooltip);

    QLineEdit* width_ = nullptr;
    QLineEdit* height_ = nullptr;
    QLabel* widthUnit_ = nullptr;
    QLabel* heightUnit_ = nullptr;
    QPushButton* backgroundPill_ = nullptr;
    QPushButton* unitPill_ = nullptr;
    QPushButton* resolutionPill_ = nullptr;
    QLabel* warning_ = nullptr;
    QPushButton* create_ = nullptr;
    Unit unit_ = Unit::Pixels;
    Background background_ = Background::Transparent;
    double resolution_ = 72;
};

} // namespace pe
