#include "ui/ProjectTabs.h"

#include "icons/IconProvider.h"
#include "theme/Theme.h"

#include <QEvent>
#include <QFontMetricsF>
#include <QHelpEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QToolTip>
#include <algorithm>
#include <cmath>

namespace pe {

namespace {
double token(const char* key) { return Theme::size(QString::fromLatin1(key)); }
double spacing() { return token("size.projectTabs.spacing"); }

QFont tabFont(bool active) {
    QFont font = Theme::font(FontRole::Control);
    font.setPixelSize(int(token("size.projectTabs.fontSize")));
    font.setWeight(active ? QFont::DemiBold : QFont::Medium);
    return font;
}
} // namespace

double ProjectTabOverflow::contentWidth() const {
    if (!visible.isEmpty()) return visible.last().x + visible.last().width;
    return pill ? pill->first + pill->second : 0;
}

QString projectTabOverflowLabel(int hiddenCount) {
    return hiddenCount == 1 ? QObject::tr("1 more tab") : QObject::tr("%1 more tabs").arg(hiddenCount);
}

ProjectTabOverflow projectTabOverflow(const QList<QUuid>& order, const QHash<QUuid, double>& widths, const QUuid& selected,
                                      double availableWidth, const std::function<double(int)>& pillWidth, double gap) {
    ProjectTabOverflow result;
    if (order.isEmpty()) return result;
    const auto span = [&](const QList<QUuid>& ids) {
        if (ids.isEmpty()) return 0.0;
        double total = gap * double(ids.size() - 1);
        for (const QUuid& id : ids) total += widths.value(id);
        return total;
    };
    const auto place = [&](const QList<QUuid>& ids, double x) {
        QList<ProjectTabSlot> places;
        for (const QUuid& id : ids) {
            const double width = widths.value(id);
            places.append({id, x, width});
            x += width + gap;
        }
        return places;
    };
    // Not yet measured, or everything fits: no pill.
    if (availableWidth <= 0 || span(order) <= availableWidth) {
        result.visible = place(order, 0);
        return result;
    }
    qsizetype shown = order.size();
    while (shown > 1) {
        const qsizetype hidden = order.size() - shown;
        if (pillWidth(int(hidden)) + gap + span(order.mid(hidden)) <= availableWidth) break;
        --shown;
    }
    QList<QUuid> visibleIDs = order.mid(order.size() - shown);
    QList<QUuid> hiddenIDs = order.mid(0, order.size() - shown);
    if (hiddenIDs.contains(selected)) {
        const QUuid bumped = visibleIDs.first();
        hiddenIDs.removeAll(selected);
        hiddenIDs.append(bumped);
        visibleIDs[0] = selected;
        // The selected tab can be wider than the one it replaced: hide the ones after it until the row fits again.
        while (visibleIDs.size() > 1 && pillWidth(int(hiddenIDs.size())) + gap + span(visibleIDs) > availableWidth)
            hiddenIDs.append(visibleIDs.takeAt(1));
    }
    const double pill = pillWidth(int(hiddenIDs.size()));
    result.pill = std::pair{0.0, pill};
    result.visible = place(visibleIDs, pill + gap);
    result.hidden = hiddenIDs;
    return result;
}

// MARK: - The strip

ProjectTabStrip::ProjectTabStrip(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("ProjectTabs"));
    setAccessibleName(tr("Project tabs"));
    setMouseTracking(true);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setFixedHeight(int(token("size.projectTabs.height")));
    connect(&Theme::instance(), &Theme::changed, this, qOverload<>(&QWidget::update));
}

QSize ProjectTabStrip::sizeHint() const {
    double content = 0;
    for (const Tab& tab : tabs_) content += pillWidth(tab, tab.id == selected_) + spacing();
    return QSize(std::max(int(std::ceil(content)), minimumSizeHint().width()), int(token("size.projectTabs.height")));
}

QSize ProjectTabStrip::minimumSizeHint() const { return QSize(int(token("size.projectTabs.minWidth")), int(token("size.projectTabs.height"))); }

void ProjectTabStrip::setTabs(const QList<Tab>& tabs, const QUuid& selected) {
    const bool sameOrder = [&] {
        if (tabs.size() != tabs_.size()) return false;
        for (qsizetype i = 0; i < tabs.size(); ++i)
            if (tabs[i].id != tabs_[i].id) return false;
        return true;
    }();
    tabs_ = tabs;
    selected_ = selected;
    // A tab that went away mid-drag ends the drag.
    if (!sameOrder) {
        press_.reset();
        reorder_.reset();
    }
    hoveredClose_.reset();
    update();
}

void ProjectTabStrip::setSwitchingEnabled(bool on) {
    if (switching_ == on) return;
    switching_ = on;
    update();
}

const ProjectTabStrip::Tab* ProjectTabStrip::find(const QUuid& id) const {
    for (const Tab& tab : tabs_)
        if (tab.id == id) return &tab;
    return nullptr;
}

double ProjectTabStrip::labelWidth(const Tab& tab, bool active) const {
    const double title = std::ceil(QFontMetricsF(tabFont(active)).horizontalAdvance(tab.title));
    const double dot = tab.modified ? token("size.projectTabs.dot") + token("size.projectTabs.dotGap") : 0;
    return std::clamp(title + dot, token("size.projectTabs.labelMin"), token("size.projectTabs.labelMax"));
}

double ProjectTabStrip::pillWidth(const Tab& tab, bool active) const {
    const double leading = token("size.projectTabs.paddingX");
    const double trailing = tab.closable ? token("size.projectTabs.closePadding") + token("size.projectTabs.closeWidth") +
                                               token("size.projectTabs.closeTrailing")
                                         : token("size.projectTabs.paddingX");
    return labelWidth(tab, active) + leading + trailing;
}

double ProjectTabStrip::overflowPillWidth(int hiddenCount) const {
    const double text = std::ceil(QFontMetricsF(tabFont(false)).horizontalAdvance(projectTabOverflowLabel(hiddenCount)));
    return text + 2 * token("size.projectTabs.paddingX") + token("size.projectTabs.chevronGap") + token("size.projectTabs.chevron");
}

QHash<QUuid, double> ProjectTabStrip::widths() const {
    QHash<QUuid, double> result;
    for (const Tab& tab : tabs_) result.insert(tab.id, pillWidth(tab, tab.id == selected_));
    return result;
}

ProjectTabOverflow ProjectTabStrip::layout() const {
    QList<QUuid> order;
    for (const Tab& tab : tabs_) order.append(tab.id);
    return projectTabOverflow(order, widths(), selected_, width(), [this](int hidden) { return overflowPillWidth(hidden); }, spacing());
}

int ProjectTabStrip::Reorder::nearestSlot(double gap) const {
    const double x = originX + translation;
    QList<double> places;
    for (const QUuid& other : others) places.append(compactedX.value(other, startX));
    places.append(others.isEmpty() ? startX : compactedX.value(others.last(), startX) + widths.value(others.last()) + gap);
    int best = 0;
    for (int i = 1; i < places.size(); ++i)
        if (std::abs(places[i] - x) < std::abs(places[best] - x)) best = i;
    return best;
}

double ProjectTabStrip::renderX(const ProjectTabSlot& slot, double contentWidth) const {
    if (!reorder_) return slot.x;
    if (slot.id == reorder_->id)
        return std::min(std::max(reorder_->originX + reorder_->translation, reorder_->startX),
                        std::max(reorder_->startX, contentWidth - slot.width));
    const qsizetype index = reorder_->others.indexOf(slot.id);
    if (index < 0 || !reorder_->compactedX.contains(slot.id)) return slot.x;
    const double x = reorder_->compactedX.value(slot.id);
    return index >= reorder_->target ? x + reorder_->widths.value(reorder_->id) + spacing() : x;
}

std::optional<QRectF> ProjectTabStrip::tabRect(const QUuid& id) const {
    const ProjectTabOverflow placed = layout();
    const double top = (height() - token("size.projectTabs.pillHeight")) / 2;
    for (const ProjectTabSlot& slot : placed.visible)
        if (slot.id == id) return QRectF(renderX(slot, placed.contentWidth()), top, slot.width, token("size.projectTabs.pillHeight"));
    return std::nullopt;
}

std::optional<QRectF> ProjectTabStrip::closeRect(const QUuid& id) const {
    const Tab* tab = find(id);
    const auto rect = tabRect(id);
    if (!tab || !tab->closable || !rect) return std::nullopt;
    const double right = rect->right() - token("size.projectTabs.closeTrailing");
    return QRectF(right - token("size.projectTabs.closeWidth"), rect->top(), token("size.projectTabs.closeWidth"), rect->height());
}

std::optional<QUuid> ProjectTabStrip::tabAt(QPointF point) const {
    for (const Tab& tab : tabs_)
        if (const auto rect = tabRect(tab.id); rect && rect->contains(point)) return tab.id;
    return std::nullopt;
}

std::optional<QRectF> ProjectTabStrip::overflowRect() const {
    const ProjectTabOverflow placed = layout();
    if (!placed.pill) return std::nullopt;
    const double height = token("size.projectTabs.pillHeight");
    return QRectF(placed.pill->first, (this->height() - height) / 2, placed.pill->second, height);
}

void ProjectTabStrip::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const ProjectTabOverflow placed = layout();
    const double radius = token("size.projectTabs.pillHeight") / 2;
    const QColor inactiveFill = Theme::color(QStringLiteral("color.projectTab.inactive"));
    const QColor inactiveText = Theme::color(QStringLiteral("color.projectTab.inactiveText"));
    const double padding = token("size.projectTabs.paddingX");
    if (const auto pill = overflowRect()) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(inactiveFill);
        painter.drawRoundedRect(*pill, radius, radius);
        painter.setOpacity(switching_ ? 1 : 0.5);
        painter.setFont(tabFont(false));
        painter.setPen(inactiveText);
        const QRectF text = pill->adjusted(padding, 0, -padding, 0);
        painter.drawText(text, Qt::AlignLeft | Qt::AlignVCenter, projectTabOverflowLabel(int(placed.hidden.size())));
        const double chevron = token("size.projectTabs.chevron");
        const QRectF icon(text.right() - chevron, text.center().y() - chevron / 2, chevron, chevron);
        Icons::get(Icon::ChevronDown).paint(&painter, icon.toAlignedRect());
        painter.setOpacity(1);
    }
    // The dragged tab last, over the others.
    QList<ProjectTabSlot> order = placed.visible;
    if (reorder_)
        std::stable_partition(order.begin(), order.end(), [this](const ProjectTabSlot& slot) { return slot.id != reorder_->id; });
    for (const ProjectTabSlot& slot : order) {
        const Tab* tab = find(slot.id);
        const auto rect = tabRect(slot.id);
        if (!tab || !rect) continue;
        const bool active = tab->id == selected_;
        painter.setPen(Qt::NoPen);
        painter.setBrush(active ? Theme::color(QStringLiteral("color.projectTab.active")) : inactiveFill);
        painter.drawRoundedRect(*rect, radius, radius);
        const QColor text = active ? Theme::color(QStringLiteral("color.ink")) : inactiveText;
        painter.setOpacity(switching_ || active ? 1 : 0.5);
        double x = rect->left() + padding;
        const double label = labelWidth(*tab, active);
        if (tab->modified) {
            const double dot = token("size.projectTabs.dot");
            painter.setBrush(text);
            painter.drawEllipse(QRectF(x, rect->center().y() - dot / 2, dot, dot));
            x += dot + token("size.projectTabs.dotGap");
        }
        painter.setFont(tabFont(active));
        painter.setPen(text);
        const QRectF titleRect(x, rect->top(), rect->left() + padding + label - x, rect->height());
        painter.drawText(titleRect, Qt::AlignLeft | Qt::AlignVCenter,
                         QFontMetricsF(painter.font()).elidedText(tab->title, Qt::ElideRight, titleRect.width()));
        if (const auto close = closeRect(tab->id)) {
            if (hoveredClose_ == tab->id && switching_) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(Theme::color(QStringLiteral("color.control.hover")));
                const double side = close->width();
                painter.drawEllipse(QRectF(close->center().x() - side / 2, close->center().y() - side / 2, side, side));
            }
            painter.setPen(QPen(active ? Theme::color(QStringLiteral("color.ink.muted")) : inactiveText,
                                token("size.projectTabs.closeStroke"), Qt::SolidLine, Qt::RoundCap));
            const double arm = token("size.projectTabs.closeGlyph") / 2;
            const QPointF c = close->center();
            painter.drawLine(c + QPointF(-arm, -arm), c + QPointF(arm, arm));
            painter.drawLine(c + QPointF(-arm, arm), c + QPointF(arm, -arm));
        }
        painter.setOpacity(1);
    }
}

bool ProjectTabStrip::event(QEvent* event) {
    if (event->type() == QEvent::ToolTip) {
        auto* help = static_cast<QHelpEvent*>(event);
        const QPointF at = help->pos();
        QString text;
        if (const auto pill = overflowRect(); pill && pill->contains(at)) text = projectTabOverflowLabel(int(layout().hidden.size()));
        for (const Tab& tab : tabs_) {
            if (const auto close = closeRect(tab.id); close && close->contains(at)) text = tr("Close %1").arg(tab.title);
            else if (const auto rect = tabRect(tab.id); rect && rect->contains(at)) text = tab.title;
            if (!text.isEmpty()) break;
        }
        if (text.isEmpty()) QToolTip::hideText();
        else QToolTip::showText(help->globalPos(), text, this);
        return true;
    }
    return QWidget::event(event);
}

void ProjectTabStrip::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return QWidget::mousePressEvent(event);
    const QPointF at = event->position();
    if (const auto pill = overflowRect(); pill && pill->contains(at)) {
        showOverflowMenu();
        return;
    }
    for (const Tab& tab : tabs_) {
        const auto rect = tabRect(tab.id);
        if (!rect || !rect->contains(at)) continue;
        const auto close = closeRect(tab.id);
        press_ = Press{tab.id, at.x(), close && close->contains(at)};
        return;
    }
    QWidget::mousePressEvent(event);
}

void ProjectTabStrip::mouseMoveEvent(QMouseEvent* event) {
    const QPointF at = event->position();
    if (press_ && !press_->onClose) {
        const double translation = at.x() - press_->startX;
        if (!reorder_) {
            if (!switching_ || std::abs(translation) < token("size.projectTabs.dragThreshold")) return;
            // Dragging a tab selects it, as in browsers.
            if (press_->id != selected_) emit selectRequested(press_->id);
            const ProjectTabOverflow placed = layout();
            const QHash<QUuid, double> tabWidths = widths();
            Reorder state;
            state.id = press_->id;
            state.widths = tabWidths;
            state.startX = placed.visible.isEmpty() ? 0 : placed.visible.first().x;
            double x = state.startX;
            for (const ProjectTabSlot& slot : placed.visible) {
                if (slot.id == state.id) {
                    state.originX = slot.x;
                    continue;
                }
                state.others.append(slot.id);
                state.compactedX.insert(slot.id, x);
                x += tabWidths.value(slot.id) + spacing();
            }
            reorder_ = state;
        }
        reorder_->translation = translation;
        reorder_->target = reorder_->nearestSlot(spacing());
        update();
        return;
    }
    std::optional<QUuid> hovered;
    for (const Tab& tab : tabs_)
        if (const auto close = closeRect(tab.id); close && close->contains(at)) hovered = tab.id;
    if (hovered != hoveredClose_) {
        hoveredClose_ = hovered;
        update();
    }
}

void ProjectTabStrip::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton || !press_) return QWidget::mouseReleaseEvent(event);
    const Press press = *press_;
    press_.reset();
    if (reorder_) {
        const Reorder state = *reorder_;
        reorder_.reset();
        update();
        if (!switching_) return;
        // Only the tabs visible when the drag began move; the rest stay where they were in the whole order.
        QList<QUuid> order;
        for (const Tab& tab : tabs_) order.append(tab.id);
        const qsizetype from = order.indexOf(state.id);
        if (from < 0) return;
        qsizetype target = from;
        if (state.target < state.others.size()) target = order.indexOf(state.others[state.target]);
        else if (!state.others.isEmpty()) target = order.indexOf(state.others.last()) + 1;
        if (from < target) --target;
        if (target != from) emit moveRequested(state.id, int(target));
        return;
    }
    const QPointF at = event->position();
    if (press.onClose) {
        if (const auto close = closeRect(press.id); close && close->contains(at) && switching_) emit closeRequested(press.id);
        return;
    }
    if (const auto rect = tabRect(press.id); rect && rect->contains(at) && press.id != selected_ && switching_)
        emit selectRequested(press.id);
}

void ProjectTabStrip::leaveEvent(QEvent* event) {
    if (hoveredClose_) {
        hoveredClose_.reset();
        update();
    }
    QWidget::leaveEvent(event);
}

// The hidden tabs in their real order, unsaved ones marked, dropping down below the pill.
void ProjectTabStrip::showOverflowMenu() {
    if (!switching_) return;
    const auto pill = overflowRect();
    if (!pill) return;
    QMenu menu(this);
    menu.setObjectName(QStringLiteral("ProjectTabsOverflowMenu"));
    for (const QUuid& id : layout().hidden) {
        const Tab* tab = find(id);
        if (!tab) continue;
        QAction* action = menu.addAction((tab->modified ? QStringLiteral("• ") : QString()) + tab->title);
        connect(action, &QAction::triggered, this, [this, id] { emit selectRequested(id); });
    }
    menu.exec(mapToGlobal(QPoint(int(pill->left()), int(pill->bottom()) + int(token("size.projectTabs.menuOffset")))));
}

} // namespace pe
