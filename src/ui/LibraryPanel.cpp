#include "ui/LibraryPanel.h"

#include "document/EditorSession.h"
#include "document/Swatches.h"
#include "document/Symbols.h"
#include "document/Vector.h"
#include "icons/IconProvider.h"
#include "theme/Theme.h"

#include <QAction>
#include <QApplication>
#include <QFrame>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QSettings>
#include <QToolButton>
#include <QVBoxLayout>

namespace pe {

namespace {

int token(const char* key) { return Theme::size(QString::fromLatin1(key)); }

QFrame* divider(QWidget* parent) {
    auto* line = new QFrame(parent);
    line->setObjectName(QStringLiteral("Divider"));
    line->setFixedHeight(token("size.divider"));
    return line;
}

bool isOpen(const QToolButton* title) { return title->property("open").toBool(); }

// A folded section's title says how many it holds.
QString entriesLabel(const QString& title, int count) {
    return count > 0 ? QStringLiteral("%1  %2").arg(title).arg(count) : title;
}

} // namespace

// The swatches as a wrapping grid of squares.
class SwatchGrid : public QWidget {
public:
    explicit SwatchGrid(QWidget* parent) : QWidget(parent) {
        setObjectName(QStringLiteral("LibrarySwatches"));
        setMouseTracking(true);
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    }
    void setSwatches(const QList<ColorSwatch>& list) {
        swatches_ = list;
        updateGeometry();
        update();
    }
    const QList<ColorSwatch>& swatches() const { return swatches_; }
    std::function<void(const QString&, Qt::KeyboardModifiers)> clicked;
    std::function<void(const QString&, QPoint)> menu;

    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int width) const override {
        const int side = token("size.library.swatch"), gap = token("size.library.swatchGap");
        const int perRow = std::max(1, (width - gap) / (side + gap));
        const int rows = std::max(1, int((swatches_.size() + perRow - 1) / perRow));
        return gap + rows * (side + gap);
    }
    QSize sizeHint() const override { return {200, heightForWidth(200)}; }
    QSize minimumSizeHint() const override { return {token("size.library.swatch") * 2, heightForWidth(width() > 0 ? width() : 200)}; }

    QRect cell(int index) const {
        const int side = token("size.library.swatch"), gap = token("size.library.swatchGap");
        const int perRow = std::max(1, (width() - gap) / (side + gap));
        return QRect(gap + (index % perRow) * (side + gap), gap + (index / perRow) * (side + gap), side, side);
    }
    int at(QPoint p) const {
        for (int i = 0; i < swatches_.size(); ++i)
            if (cell(i).contains(p)) return i;
        return -1;
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        if (swatches_.isEmpty()) {
            painter.setPen(Theme::color(QStringLiteral("color.ink.disabled")));
            painter.setFont(Theme::font(FontRole::Caption));
            painter.drawText(rect().adjusted(token("size.library.swatchGap"), 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter,
                             QApplication::translate("LibraryPanel", "No swatches yet"));
            return;
        }
        for (int i = 0; i < swatches_.size(); ++i) {
            const QRectF box = QRectF(cell(i)).adjusted(0.5, 0.5, -0.5, -0.5);
            painter.setPen(QPen(Theme::color(QStringLiteral("color.library.swatchEdge")), 1));
            painter.setBrush(swatches_[i].color);
            painter.drawRoundedRect(box, 3, 3);
            if (swatches_[i].global) {
                // Illustrator's mark for a global color: a white corner, lower right.
                QPainterPath corner;
                corner.moveTo(box.right(), box.bottom() - box.height() * 0.45);
                corner.lineTo(box.right(), box.bottom());
                corner.lineTo(box.right() - box.width() * 0.45, box.bottom());
                corner.closeSubpath();
                painter.setPen(Qt::NoPen);
                painter.setBrush(Theme::color(QStringLiteral("color.library.globalMark")));
                painter.drawPath(corner);
            }
            if (i == hover_) {
                painter.setPen(QPen(Theme::color(QStringLiteral("color.accent")), 1.5));
                painter.setBrush(Qt::NoBrush);
                painter.drawRoundedRect(box.adjusted(-1, -1, 1, 1), 3, 3);
            }
        }
    }
    void mouseMoveEvent(QMouseEvent* event) override {
        const int index = at(event->position().toPoint());
        if (index != hover_) {
            hover_ = index;
            setToolTip(index >= 0 ? swatches_[index].name + (swatches_[index].global ? QApplication::translate("LibraryPanel", " (global)") : QString())
                                  : QString());
            update();
        }
    }
    void leaveEvent(QEvent*) override {
        hover_ = -1;
        update();
    }
    void mousePressEvent(QMouseEvent* event) override {
        const int index = at(event->position().toPoint());
        if (index < 0) return;
        if (event->button() == Qt::LeftButton && clicked) clicked(swatches_[index].id, event->modifiers());
        if (event->button() == Qt::RightButton && menu) menu(swatches_[index].id, event->globalPosition().toPoint());
    }

private:
    QList<ColorSwatch> swatches_;
    int hover_ = -1;
};

LibraryPanel::LibraryPanel(EditorSession* session, QWidget* parent) : QWidget(parent), session_(session) {
    setObjectName(QStringLiteral("LibraryPanel"));
    setAttribute(Qt::WA_StyledBackground);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    const int left = token("size.layersPanel.headerPaddingLeft"), right = token("size.layersPanel.headerPaddingRight");
    // A section's title row: a disclosure arrow and the title fold its body away (remembered), buttons at the right.
    const auto header = [&](const QString& text, const QString& key, bool openByDefault, QList<QToolButton*> buttons) {
        auto* box = new QWidget(this);
        auto* row = new QHBoxLayout(box);
        row->setContentsMargins(left - 8, token("size.layersPanel.headerPaddingY"), right - 6, token("size.layersPanel.headerPaddingY") / 2);
        row->setSpacing(2);
        auto* title = new QToolButton(box);
        title->setObjectName(QStringLiteral("LibrarySection"));
        title->setText(text);
        title->setFont(Theme::font(FontRole::ControlStrong));
        title->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        title->setAutoRaise(true);
        title->setFocusPolicy(Qt::NoFocus);
        title->setProperty("open", QSettings().value(QStringLiteral("library/") + key, openByDefault).toBool());
        title->setArrowType(title->property("open").toBool() ? Qt::DownArrow : Qt::RightArrow);
        row->addWidget(title);
        row->addStretch(1);
        for (QToolButton* button : buttons) {
            button->setParent(box);
            row->addWidget(button);
        }
        layout->addWidget(box);
        return title;
    };
    const auto button = [](const QString& name, const QString& text, const QString& tip) {
        auto* b = new QToolButton;
        b->setObjectName(name);
        b->setText(text);
        b->setToolTip(tip);
        b->setAccessibleName(tip);
        b->setFocusPolicy(Qt::NoFocus);
        b->setAutoRaise(true);
        return b;
    };

    // Swatches.
    addSwatch_ = button(QStringLiteral("LibraryAddSwatch"), QString(), tr("Add the selected path's fill, or the foreground color, as a swatch"));
    addSwatch_->setIcon(Icons::get(Icon::Add));
    addGlobal_ = button(QStringLiteral("LibraryAddGlobal"), tr("+ Global"), tr("Add it as a global color: paths painted with it change when it does"));
    swatchesTitle_ = header(tr("Swatches"), QStringLiteral("swatchesOpen"), true, {addGlobal_, addSwatch_});
    grid_ = new SwatchGrid(this);
    grid_->setContentsMargins(left - token("size.library.swatchGap"), 0, right, 0);
    auto* gridBox = new QWidget(this);
    auto* gridRow = new QHBoxLayout(gridBox);
    gridRow->setContentsMargins(left - token("size.library.swatchGap"), 0, right, 4);
    gridRow->addWidget(grid_);
    layout->addWidget(gridBox);
    swatchesBody_ = gridBox;
    layout->addWidget(divider(this));

    // Symbols.
    createSymbol_ = button(QStringLiteral("LibraryCreateSymbol"), tr("Create"), tr("Make a symbol of the selected layers"));
    placeSymbol_ = button(QStringLiteral("LibraryPlaceSymbol"), tr("Place"), tr("Add another instance of the symbol"));
    detachSymbol_ = button(QStringLiteral("LibraryDetachSymbol"), tr("Detach"), tr("Turn the selected instance into a plain folder"));
    symbolsTitle_ = header(tr("Symbols"), QStringLiteral("symbolsOpen"), false, {createSymbol_, placeSymbol_, detachSymbol_});
    symbols_ = new QListWidget(this);
    symbols_->setObjectName(QStringLiteral("LibrarySymbols"));
    symbols_->setFrameShape(QFrame::NoFrame);
    symbols_->setFocusPolicy(Qt::NoFocus);
    auto* listBox = new QWidget(this);
    auto* listRow = new QHBoxLayout(listBox);
    listRow->setContentsMargins(left - 4, 0, right, 6);
    listRow->addWidget(symbols_);
    layout->addWidget(listBox);
    symbolsBody_ = listBox;
    for (QToolButton* title : {swatchesTitle_, symbolsTitle_})
        connect(title, &QToolButton::clicked, this, [this, title] { setSectionOpen(title, !title->property("open").toBool()); });

    // What the color to add is: the selected path's top fill, else the foreground color.
    const auto colorToAdd = [this] {
        if (session_->vectorStyleLayer()) {
            const VectorStyle style = session_->displayedVectorStyle();
            if (!style.fills.isEmpty() && style.fills.last().kind == PaintKind::Solid) return style.fills.last().color;
        }
        return session_->foregroundColor();
    };
    connect(addSwatch_, &QToolButton::clicked, this, [this, colorToAdd] { session_->addSwatch(colorToAdd()); });
    connect(addGlobal_, &QToolButton::clicked, this, [this, colorToAdd] {
        const QString id = session_->addSwatch(colorToAdd(), true);
        // The selected path's fill becomes the first user of the new global color.
        if (session_->vectorStyleLayer()) session_->useSwatch(id, true);
    });
    grid_->clicked = [this](const QString& id, Qt::KeyboardModifiers modifiers) {
        session_->useSwatch(id, !(modifiers & (Qt::AltModifier | Qt::ShiftModifier)));
    };
    grid_->menu = [this](const QString& id, QPoint at) { swatchMenu(id, at); };

    connect(createSymbol_, &QToolButton::clicked, this, [this] { session_->createSymbol(); });
    connect(placeSymbol_, &QToolButton::clicked, this, [this] {
        if (const QString id = currentSymbol(); !id.isEmpty()) session_->placeSymbol(id);
    });
    connect(detachSymbol_, &QToolButton::clicked, this, [this] { session_->detachSymbol(); });
    connect(symbols_, &QListWidget::itemSelectionChanged, this, [this] { placeSymbol_->setEnabled(!currentSymbol().isEmpty()); });
    connect(symbols_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* item) {
        const QString id = item->data(Qt::UserRole).toString();
        bool ok = false;
        const QString name = QInputDialog::getText(this, tr("Rename Symbol"), tr("Name:"), QLineEdit::Normal,
                                                   item->data(Qt::UserRole + 1).toString(), &ok);
        if (ok) session_->renameSymbol(id, name);
    });

    for (auto signal : {&EditorSession::documentChanged, &EditorSession::activeLayerChanged, &EditorSession::vectorChanged})
        connect(session_, signal, this, &LibraryPanel::sync);
    connect(&Theme::instance(), &Theme::changed, this, [this] {
        addSwatch_->setIcon(Icons::get(Icon::Add));
        grid_->update();
    });
    sync();
}

void LibraryPanel::setSectionOpen(QToolButton* title, bool open) {
    title->setProperty("open", open);
    title->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
    QSettings().setValue(QStringLiteral("library/") + (title == swatchesTitle_ ? QStringLiteral("swatchesOpen") : QStringLiteral("symbolsOpen")), open);
    sync();
}

QString LibraryPanel::currentSymbol() const {
    const QListWidgetItem* item = symbols_->currentItem();
    return item && item->isSelected() ? item->data(Qt::UserRole).toString() : QString();
}

void LibraryPanel::sync() {
    const bool open = session_->document().has_value();
    setEnabled(open);
    grid_->setSwatches(session_->documentSwatches());
    grid_->updateGeometry();
    // The symbol list, keeping the one picked.
    const QString picked = currentSymbol();
    const QList<Symbols::Entry> entries = session_->documentSymbols();
    symbols_->blockSignals(true);
    symbols_->clear();
    for (const Symbols::Entry& entry : entries) {
        auto* item = new QListWidgetItem(tr("%1  (%2)").arg(entry.name).arg(entry.count), symbols_);
        item->setData(Qt::UserRole, entry.id);
        item->setData(Qt::UserRole + 1, entry.name);
        if (entry.id == picked || (picked.isEmpty() && entries.size() == 1)) item->setSelected(true), symbols_->setCurrentItem(item);
    }
    if (entries.isEmpty()) {
        auto* item = new QListWidgetItem(tr("Select layers and press Create"), symbols_);
        item->setFlags(Qt::NoItemFlags);
    }
    symbols_->blockSignals(false);
    // A new symbol unfolds the list to show it.
    if (symbolCount_ >= 0 && entries.size() > symbolCount_ && !isOpen(symbolsTitle_)) {
        symbolCount_ = int(entries.size());
        setSectionOpen(symbolsTitle_, true); // Syncs again.
        return;
    }
    symbolCount_ = int(entries.size());
    // As tall as its rows, up to a few.
    const int rows = std::clamp(int(symbols_->count()), 1, token("size.library.symbolRows"));
    symbols_->setFixedHeight(rows * (symbols_->sizeHintForRow(0) > 0 ? symbols_->sizeHintForRow(0) : fontMetrics().height() + 8) + 4);
    swatchesBody_->setVisible(isOpen(swatchesTitle_));
    symbolsBody_->setVisible(isOpen(symbolsTitle_));
    swatchesTitle_->setText(entriesLabel(tr("Swatches"), int(grid_->swatches().size())));
    symbolsTitle_->setText(entriesLabel(tr("Symbols"), int(entries.size())));
    createSymbol_->setEnabled(session_->canCreateSymbol());
    placeSymbol_->setEnabled(!currentSymbol().isEmpty());
    detachSymbol_->setEnabled(session_->canDetachSymbol());
}

void LibraryPanel::swatchMenu(const QString& id, const QPoint& globalPos) {
    const QList<ColorSwatch> list = session_->documentSwatches();
    const ColorSwatch* swatch = findSwatch(list, id);
    if (!swatch) return;
    const ColorSwatch picked = *swatch;
    QMenu menu(this);
    menu.addAction(tr("Apply to Fill"), this, [this, id] { session_->useSwatch(id, true); });
    menu.addAction(tr("Apply to Stroke"), this, [this, id] { session_->useSwatch(id, false); });
    menu.addSeparator();
    menu.addAction(tr("Set to Foreground Color"), this, [this, id] { session_->setSwatchColor(id, session_->foregroundColor()); });
    if (session_->vectorStyleLayer()) {
        const VectorStyle style = session_->displayedVectorStyle();
        if (!style.fills.isEmpty() && style.fills.last().kind == PaintKind::Solid) {
            const QColor fill = style.fills.last().color;
            menu.addAction(tr("Set to Selected Fill"), this, [this, id, fill] { session_->setSwatchColor(id, fill); });
        }
    }
    QAction* global = menu.addAction(tr("Global Color"));
    global->setCheckable(true);
    global->setChecked(picked.global);
    connect(global, &QAction::toggled, this, [this, id](bool on) { session_->setSwatchGlobal(id, on); });
    menu.addAction(tr("Rename…"), this, [this, picked] {
        bool ok = false;
        const QString name = QInputDialog::getText(this, tr("Rename Swatch"), tr("Name:"), QLineEdit::Normal, picked.name, &ok);
        if (ok) session_->renameSwatch(picked.id, name);
    });
    menu.addSeparator();
    menu.addAction(tr("Delete"), this, [this, id] { session_->removeSwatch(id); });
    menu.exec(globalPos);
}

} // namespace pe
