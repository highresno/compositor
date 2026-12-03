#pragma once

#include <QLabel>
#include <QWidget>

class QLineEdit;
class QPushButton;
class QSlider;
class QStackedWidget;
class QToolButton;

namespace pe {

class EditorSession;
class LayerListModel;
class LayerListView;

// "Opacity" that changes the value when dragged sideways, one percent a point, as the original's scrubbable labels.
class ScrubLabel : public QLabel {
    Q_OBJECT
public:
    using QLabel::QLabel;
signals:
    void scrubStarted();
    void scrubbed(double delta);
    void scrubFinished();

protected:
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void enterEvent(QEnterEvent* event) override;

private:
    double lastX_ = 0;
    bool scrubbing_ = false;
};

// The Layers panel on the right (LayersPanel.swift): the title with search and type filter, the active layer's
// blend mode and opacity, the layer list (or an empty state), and the footer's buttons.
class LayersPanel : public QWidget {
    Q_OBJECT
public:
    explicit LayersPanel(EditorSession* session, QWidget* parent = nullptr);
    void renameActiveLayer();

signals:
    // A footer button for a feature that arrives in a later part; the window tells the user.
    void unavailable(const QString& feature);

private:
    QWidget* buildHeader();
    QWidget* buildAppearance();
    QWidget* buildFooter();
    QWidget* buildEmptyState();
    QToolButton* footerButton(int icon, const QString& tooltip);
    void refresh();
    void syncOpacity();
    void applyPercentage();
    void setSearching(bool searching);
    void showKindFilter();

    EditorSession* session_;
    LayerListModel* model_;
    LayerListView* list_;
    QStackedWidget* body_;
    QLabel* emptyTitle_;
    QLabel* emptyDetail_;
    QLabel* emptyIcon_;
    QPushButton* clearFilter_;
    QLabel* title_;
    QLineEdit* search_;
    QToolButton* searchButton_;
    QToolButton* filterButton_;
    QWidget* blendRow_;
    QPushButton* blend_;
    QWidget* opacityRow_;
    QSlider* opacity_;
    QLineEdit* percent_;
    QToolButton* newLayer_;
    QToolButton* newFolder_;
    QToolButton* mask_;
    QToolButton* adjustment_;
    QToolButton* filterLayer_;
    QToolButton* effects_;
    QToolButton* delete_;
    bool sliding_ = false;
};

} // namespace pe
