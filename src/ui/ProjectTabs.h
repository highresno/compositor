#pragma once

#include <QList>
#include <QHash>
#include <QString>
#include <QUuid>
#include <QWidget>
#include <functional>
#include <optional>

namespace pe {

// Where each pill sits in the project tab strip (ProjectTabLayout.swift).
struct ProjectTabSlot {
    QUuid id;
    double x = 0, width = 0;
    friend bool operator==(const ProjectTabSlot&, const ProjectTabSlot&) = default;
};

// What the strip draws: the tabs that fit, the ones that don't (for the overflow menu, in their real order), and the
// overflow pill's slot at the far left when there are any.
struct ProjectTabOverflow {
    QList<ProjectTabSlot> visible;
    QList<QUuid> hidden;
    std::optional<std::pair<double, double>> pill; // x, width
    double contentWidth() const;
};

// "N more tabs", singular for one.
QString projectTabOverflowLabel(int hiddenCount);

// Lays the strip out left to right: everything shows when it all fits. Otherwise tabs drop from the front of `order`
// until the rest fit beside an overflow pill at x = 0. The selected tab never drops: it takes the first visible slot
// and the tab there is hidden instead.
ProjectTabOverflow projectTabOverflow(const QList<QUuid>& order, const QHash<QUuid, double>& widths, const QUuid& selected,
                                      double availableWidth, const std::function<double(int)>& pillWidth, double spacing);

// The project tabs in the toolbar (ProjectTabs.swift): a pill a project with its name, a dot while it has unsaved
// changes and a close button; the selected one bolder and brighter. Dragging a tab reorders it; the tabs that don't fit
// go behind an "N more tabs" pill that lists them.
class ProjectTabStrip : public QWidget {
    Q_OBJECT
public:
    struct Tab {
        QUuid id;
        QString title;
        bool modified = false;
        bool closable = true;
    };
    explicit ProjectTabStrip(QWidget* parent = nullptr);

    void setTabs(const QList<Tab>& tabs, const QUuid& selected);
    // Off while the current project is busy with something that has to finish first: the other tabs can't be chosen.
    void setSwitchingEnabled(bool on);
    const QList<Tab>& tabs() const { return tabs_; }
    ProjectTabOverflow layout() const;
    // In this widget's coordinates, for tests and the menu.
    std::optional<QRectF> tabRect(const QUuid& id) const;
    std::optional<QRectF> closeRect(const QUuid& id) const;
    std::optional<QRectF> overflowRect() const;
    std::optional<QUuid> tabAt(QPointF point) const;
    double pillWidth(const Tab& tab, bool active) const;
    double overflowPillWidth(int hiddenCount) const;
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

signals:
    void selectRequested(const QUuid& id);
    void closeRequested(const QUuid& id);
    void moveRequested(const QUuid& id, int index); // Where the tab lands in the whole order.

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    bool event(QEvent* event) override;

private:
    double labelWidth(const Tab& tab, bool active) const;
    QHash<QUuid, double> widths() const;
    double renderX(const ProjectTabSlot& slot, double contentWidth) const;
    void showOverflowMenu();
    const Tab* find(const QUuid& id) const;

    QList<Tab> tabs_;
    QUuid selected_;
    bool switching_ = true;
    std::optional<QUuid> hoveredClose_;
    // A press on a tab, and once it has moved a few pixels, the reorder it became (TabReorderState).
    struct Press {
        QUuid id;
        double startX = 0;
        bool onClose = false;
    };
    std::optional<Press> press_;
    struct Reorder {
        QUuid id;
        QList<QUuid> others;
        QHash<QUuid, double> widths, compactedX;
        double startX = 0, originX = 0, translation = 0;
        int target = 0;
        int nearestSlot(double spacing) const;
    };
    std::optional<Reorder> reorder_;
};

} // namespace pe
