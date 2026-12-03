#include "ui/CommandPalette.h"

#include "theme/Theme.h"

#include <QAction>
#include <QApplication>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QPainter>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <numeric>

namespace pe {

namespace {

int token(const char* key) { return int(Theme::size(QString::fromLatin1(key))); }

bool isWordChar(QChar c) { return c.isLetterOrNumber(); }

// Each word starts a word of `title`, in order.
bool wordsStartWords(const QStringList& words, const QString& title) {
    qsizetype from = 0;
    for (const QString& word : words) {
        qsizetype found = -1;
        qsizetype search = from;
        while (true) {
            const qsizetype at = title.indexOf(word, search);
            if (at < 0) break;
            if (at == 0 || !title[at - 1].isLetter()) {
                found = at + word.size();
                break;
            }
            search = at + 1;
        }
        if (found < 0) return false;
        from = found;
    }
    return true;
}

// Draws a row: the title, the shortcut on the right, the chosen row highlighted.
class EntryDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        const QRectF row = QRectF(option.rect).adjusted(0, 1, 0, -1);
        if (option.state & QStyle::State_Selected) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(Theme::color(QStringLiteral("color.commandPalette.chosen")));
            const double radius = token("size.commandPalette.rowRadius");
            painter->drawRoundedRect(row, radius, radius);
        }
        const bool enabled = index.data(Qt::UserRole + 1).toBool();
        const int pad = token("size.commandPalette.rowPaddingX");
        QRectF text = row.adjusted(pad, 0, -pad, 0);
        painter->setFont(Theme::font(FontRole::Control));
        const QString shortcut = index.data(Qt::UserRole).toString();
        if (!shortcut.isEmpty()) {
            painter->setPen(Theme::color(QStringLiteral("color.ink.muted")));
            painter->drawText(text, Qt::AlignVCenter | Qt::AlignRight, shortcut);
            text.setRight(text.right() - painter->fontMetrics().horizontalAdvance(shortcut) - pad);
        }
        painter->setPen(Theme::color(enabled ? QStringLiteral("color.ink") : QStringLiteral("color.ink.disabled")));
        const QString title = (index.data(Qt::UserRole + 2).toBool() ? QStringLiteral("✓ ") : QString()) + index.data().toString();
        painter->drawText(text, Qt::AlignVCenter | Qt::AlignLeft, painter->fontMetrics().elidedText(title, Qt::ElideRight, int(text.width())));
        painter->restore();
    }
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        return QSize(QStyledItemDelegate::sizeHint(option, index).width(), token("size.commandPalette.rowHeight"));
    }
};

} // namespace

std::optional<int> CommandSearch::score(const QString& query, const QString& text) {
    QString wanted;
    for (QChar c : query.toLower())
        if (!c.isSpace()) wanted.append(c);
    if (wanted.isEmpty()) return 0;
    const QString letters = text.toLower();
    int total = 0, previous = -2;
    qsizetype from = 0;
    for (QChar c : wanted) {
        const qsizetype found = letters.indexOf(c, from);
        if (found < 0) return std::nullopt;
        const bool wordStart = found == 0 || !isWordChar(letters[found - 1]);
        total += 1 + (wordStart ? 8 : 0) + (found == previous + 1 ? 5 : 0);
        previous = int(found);
        from = found + 1;
    }
    const QString phrase = query.toLower().trimmed();
    const QStringList words = phrase.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    int tier = 1;
    if (wordsStartWords({phrase}, letters)) tier = 5;
    else if (words.size() > 1 && wordsStartWords(words, letters)) tier = 4;
    else if (letters.contains(phrase)) tier = 3;
    else if (QString(letters).remove(QLatin1Char(' ')).contains(wanted)) tier = 2;
    // Found the same way, a clearly shorter title is the likelier one; scattered letters rank by how well they fall.
    return tier * 1000000 + (tier == 1 ? total * 100 : 0) - int(letters.size() / 4);
}

QList<CommandEntry> CommandSearch::rank(const QList<CommandEntry>& entries, const QString& query) {
    struct Scored {
        int index;
        int score;
    };
    QList<Scored> scored;
    for (int i = 0; i < entries.size(); ++i)
        if (const auto s = score(query, entries[i].title)) scored.append({i, *s});
    const bool empty = query.trimmed().isEmpty();
    std::stable_sort(scored.begin(), scored.end(), [&](const Scored& a, const Scored& b) {
        if (entries[a.index].enabled != entries[b.index].enabled) return entries[a.index].enabled;
        if (empty || a.score == b.score) return a.index < b.index;
        return a.score > b.score;
    });
    QList<CommandEntry> ranked;
    for (const Scored& s : scored) ranked.append(entries[s.index]);
    return ranked;
}

namespace {

void collect(QMenu* menu, const QStringList& path, const QStringList& skipping, QList<CommandEntry>& out) {
    // Menus fill some titles in as they open (Undo's step name); this is what they'd show now.
    for (QAction* action : menu->actions()) {
        if (action->isSeparator() || !action->isVisible()) continue;
        const QString title = QString(action->text()).remove(QLatin1Char('&'));
        if (title.isEmpty() || skipping.contains(title)) continue;
        if (QMenu* sub = action->menu()) {
            collect(sub, path + QStringList{title}, skipping, out);
            continue;
        }
        CommandEntry entry;
        entry.title = (path + QStringList{title}).join(QStringLiteral(" › "));
        entry.shortcut = action->shortcut().toString(QKeySequence::NativeText);
        entry.enabled = action->isEnabled();
        entry.on = action->isCheckable() && action->isChecked();
        QPointer<QAction> target(action);
        entry.perform = [target] {
            if (target) target->trigger();
        };
        out.append(entry);
    }
}

} // namespace

QList<CommandEntry> CommandSearch::menuEntries(QMenuBar* bar, const QStringList& skipping) {
    QList<CommandEntry> entries;
    if (!bar) return entries;
    for (QAction* top : bar->actions()) {
        QMenu* menu = top->menu();
        const QString title = QString(top->text()).remove(QLatin1Char('&'));
        if (!menu || skipping.contains(title)) continue;
        collect(menu, {title}, skipping, entries);
    }
    return entries;
}

CommandPalette::CommandPalette(QWidget* parent) : QFrame(parent, Qt::Popup | Qt::FramelessWindowHint) {
    setObjectName(QStringLiteral("CommandPalette"));
    setAttribute(Qt::WA_StyledBackground);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    field_ = new QLineEdit(this);
    field_->setObjectName(QStringLiteral("CommandPaletteField"));
    field_->setPlaceholderText(tr("Search commands and tools"));
    field_->setFrame(false);
    QFont font = Theme::font(FontRole::Control);
    font.setPixelSize(token("size.commandPalette.fieldFont"));
    field_->setFont(font);
    field_->setTextMargins(token("size.commandPalette.fieldPaddingX"), token("size.commandPalette.fieldPaddingY"),
                           token("size.commandPalette.fieldPaddingX"), token("size.commandPalette.fieldPaddingY"));
    field_->installEventFilter(this);
    layout->addWidget(field_);
    auto* divider = new QFrame(this);
    divider->setObjectName(QStringLiteral("CommandPaletteDivider"));
    divider->setFixedHeight(1);
    layout->addWidget(divider);
    list_ = new QListWidget(this);
    list_->setObjectName(QStringLiteral("CommandPaletteList"));
    list_->setItemDelegate(new EntryDelegate(list_));
    list_->setFrameShape(QFrame::NoFrame);
    list_->setFocusPolicy(Qt::NoFocus);
    list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    layout->addWidget(list_, 1);
    auto* none = new QLabel(tr("No commands match"), list_);
    none->setObjectName(QStringLiteral("ToolHeaderNote"));
    none->setAlignment(Qt::AlignCenter);
    none->hide();
    connect(field_, &QLineEdit::textChanged, this, &CommandPalette::search);
    connect(list_, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) { run(list_->row(item)); });
    resize(token("size.commandPalette.width"), token("size.commandPalette.height"));
}

void CommandPalette::open(const QList<CommandEntry>& entries) {
    entries_ = entries;
    field_->clear();
    search();
    if (QWidget* window = parentWidget() ? parentWidget()->window() : nullptr) {
        const QPoint middle = window->mapToGlobal(window->rect().center());
        move(middle - QPoint(width() / 2, height() / 2));
    }
    show();
    raise();
    activateWindow();
    field_->setFocus();
}

void CommandPalette::search() {
    results_ = CommandSearch::rank(entries_, field_->text());
    list_->clear();
    for (const CommandEntry& entry : results_) {
        auto* item = new QListWidgetItem(entry.title, list_);
        item->setData(Qt::UserRole, entry.shortcut);
        item->setData(Qt::UserRole + 1, entry.enabled);
        item->setData(Qt::UserRole + 2, entry.on);
    }
    if (QLabel* none = list_->findChild<QLabel*>()) {
        none->setVisible(results_.isEmpty());
        none->setGeometry(list_->rect());
    }
    if (!results_.isEmpty()) list_->setCurrentRow(0);
}

void CommandPalette::run(int row) {
    if (row < 0 || row >= results_.size()) return;
    const CommandEntry entry = results_[row];
    if (!entry.enabled) {
        QApplication::beep();
        return;
    }
    hide();
    // Once the palette is out of the way, so a command that looks at the window finds the editor.
    if (entry.perform) QTimer::singleShot(0, parentWidget(), entry.perform);
}

bool CommandPalette::eventFilter(QObject* watched, QEvent* event) {
    if (watched == field_ && event->type() == QEvent::KeyPress) {
        auto* key = static_cast<QKeyEvent*>(event);
        const int count = list_->count();
        switch (key->key()) {
        case Qt::Key_Up:
        case Qt::Key_Down:
            if (count > 0) {
                const int step = key->key() == Qt::Key_Up ? -1 : 1;
                list_->setCurrentRow(((list_->currentRow() + step) % count + count) % count);
            }
            return true;
        case Qt::Key_Return:
        case Qt::Key_Enter: run(list_->currentRow()); return true;
        case Qt::Key_Escape: hide(); return true;
        default: break;
        }
    }
    return QFrame::eventFilter(watched, event);
}

} // namespace pe
