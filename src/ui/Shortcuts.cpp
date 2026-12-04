#include "ui/Shortcuts.h"

#include "theme/Theme.h"

#include <QAction>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QPushButton>
#include <QSettings>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace pe {

namespace {

QString clean(QString text) {
    text.remove(QLatin1Char('&'));
    text.remove(QStringLiteral("…"));
    return text.trimmed();
}

void collect(QMenu* menu, const QString& path, QList<Shortcuts::Entry>& entries) {
    for (QAction* action : menu->actions()) {
        if (action->isSeparator()) continue;
        if (QMenu* sub = action->menu()) {
            collect(sub, path + QLatin1Char('/') + clean(sub->title()), entries);
            continue;
        }
        const QString title = clean(action->text());
        if (title.isEmpty()) continue;
        // Entries that change their own titles (Invert / Invert Mask) keep the first one as their name.
        Shortcuts::Entry entry;
        entry.id = QStringLiteral("Menus:") + path + QLatin1Char('/') + title;
        entry.title = QString(path).replace(QLatin1Char('/'), QStringLiteral(" › ")) + QStringLiteral(" › ") + title;
        entry.group = QStringLiteral("Menus");
        entry.defaults = action->shortcuts();
        entry.action = action;
        entries.append(entry);
    }
}

QString label(const QKeySequence& keys) {
    return keys.isEmpty() ? QObject::tr("None") : keys.toString(QKeySequence::NativeText);
}

} // namespace

void Shortcuts::attach(QMainWindow* window) {
    entries_.clear();
    QSet<QString> seen;
    for (QAction* top : window->menuBar()->actions())
        if (QMenu* menu = top->menu()) collect(menu, clean(menu->title()), entries_);
    for (QAction* action : window->actions()) {
        if (action->menu() || action->text().isEmpty()) continue;
        if (std::any_of(entries_.cbegin(), entries_.cend(), [&](const Entry& e) { return e.action == action; })) continue;
        Entry entry;
        entry.title = clean(action->text());
        entry.id = QStringLiteral("Canvas & Layers:") + entry.title;
        entry.group = QStringLiteral("Canvas & Layers");
        entry.defaults = action->shortcuts();
        entry.action = action;
        entries_.append(entry);
    }
    // Two entries can't share an id; the later one gets a number.
    for (Entry& entry : entries_) {
        QString id = entry.id;
        for (int n = 2; seen.contains(id); ++n) id = entry.id + QStringLiteral(" %1").arg(n);
        entry.id = id;
        seen.insert(id);
        // A menu command without a key yet can be given one; it works with the menu bar hidden too.
        if (entry.group == QLatin1String("Menus") && !window->actions().contains(entry.action.data())) window->addAction(entry.action);
    }
    overrides_.clear();
    const QJsonObject saved = QJsonDocument::fromJson(QSettings().value(QLatin1String(settingsKey)).toByteArray()).object();
    for (auto it = saved.begin(); it != saved.end(); ++it)
        overrides_.insert(it.key(), QKeySequence::fromString(it.value().toString(), QKeySequence::PortableText));
    apply();
}

QList<QKeySequence> Shortcuts::keys(const Entry& entry, const QMap<QString, QKeySequence>& overrides) const {
    const auto found = overrides.constFind(entry.id);
    if (found == overrides.constEnd()) return entry.defaults;
    return found->isEmpty() ? QList<QKeySequence>() : QList<QKeySequence>{*found};
}

void Shortcuts::apply() {
    for (const Entry& entry : entries_)
        if (entry.action) entry.action->setShortcuts(keys(entry, overrides_));
}

void Shortcuts::save(const QMap<QString, QKeySequence>& overrides) {
    overrides_ = overrides;
    QJsonObject json;
    for (auto it = overrides.cbegin(); it != overrides.cend(); ++it) json.insert(it.key(), it.value().toString(QKeySequence::PortableText));
    QSettings().setValue(QLatin1String(settingsKey), QJsonDocument(json).toJson(QJsonDocument::Compact));
    apply();
}

QString Shortcuts::problem(const QMap<QString, QKeySequence>& overrides) const {
    QHash<QString, QString> used;
    for (const Entry& entry : entries_)
        for (const QKeySequence& key : keys(entry, overrides)) {
            const QString text = key.toString(QKeySequence::PortableText);
            if (text.isEmpty()) continue;
            if (used.contains(text))
                return QObject::tr("%1 is used by both “%2” and “%3”.").arg(label(key), used.value(text), entry.title);
            used.insert(text, entry.title);
        }
    return {};
}

ShortcutsDialog::ShortcutsDialog(Shortcuts* shortcuts, QWidget* parent) : QDialog(parent), shortcuts_(shortcuts) {
    setObjectName(QStringLiteral("ShortcutsDialog"));
    setWindowTitle(tr("Keyboard Shortcuts"));
    draft_ = shortcuts->overrides();
    const int spacing = Theme::size(QStringLiteral("size.shortcuts.spacing"));
    auto* column = new QVBoxLayout(this);
    column->setContentsMargins(Theme::size(QStringLiteral("size.shortcuts.padding")), Theme::size(QStringLiteral("size.shortcuts.padding")),
                               Theme::size(QStringLiteral("size.shortcuts.padding")), Theme::size(QStringLiteral("size.shortcuts.padding")));
    column->setSpacing(spacing);
    auto* intro = new QLabel(tr("Click a shortcut, then press its new key combination, or Backspace to remove it. Changes apply when you save."), this);
    intro->setWordWrap(true);
    intro->setObjectName(QStringLiteral("Secondary"));
    column->addWidget(intro);
    search_ = new QLineEdit(this);
    search_->setPlaceholderText(tr("Search shortcuts"));
    search_->setClearButtonEnabled(true);
    connect(search_, &QLineEdit::textChanged, this, &ShortcutsDialog::rebuild);
    column->addWidget(search_);
    list_ = new QTreeWidget(this);
    list_->setObjectName(QStringLiteral("ShortcutList"));
    list_->setColumnCount(2);
    list_->setHeaderHidden(true);
    list_->setRootIsDecorated(false);
    list_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    list_->header()->setSectionResizeMode(1, QHeaderView::Fixed);
    list_->header()->resizeSection(1, Theme::size(QStringLiteral("size.shortcuts.recorderWidth")));
    list_->header()->setStretchLastSection(false);
    column->addWidget(list_, 1);
    auto* fixed = new QLabel(tr("Keys that act inside the canvas stay as they are: [ and ] for brush size (with Shift, hardness), arrows "
                                "to nudge (Shift for 10 px, Ctrl to move selected pixels), digits for opacity, Tab for the tool's mode, "
                                "Space to pan, Enter and Esc to apply and cancel. Alt picks colors in painting tools; Shift constrains "
                                "and adds, Alt subtracts and draws from the center; Ctrl-drag moves selected pixels, Ctrl-Alt-drag copies "
                                "them; Alt-drag duplicates layers. Mouse gestures are fixed."),
                             this);
    fixed->setWordWrap(true);
    fixed->setObjectName(QStringLiteral("Secondary"));
    column->addWidget(fixed);
    problem_ = new QLabel(this);
    problem_->setObjectName(QStringLiteral("Warning"));
    problem_->setWordWrap(true);
    column->addWidget(problem_);
    auto* buttons = new QHBoxLayout;
    auto* defaults = new QPushButton(tr("Restore Defaults"), this);
    connect(defaults, &QPushButton::clicked, this, [this] {
        recording_.clear();
        draft_.clear();
        rebuild();
    });
    revert_ = new QPushButton(tr("Revert Changes"), this);
    connect(revert_, &QPushButton::clicked, this, [this] {
        recording_.clear();
        draft_ = shortcuts_->overrides();
        rebuild();
    });
    save_ = new QPushButton(tr("Save"), this);
    save_->setObjectName(QStringLiteral("PrimaryButton"));
    save_->setDefault(true);
    connect(save_, &QPushButton::clicked, this, &ShortcutsDialog::saveChanges);
    buttons->addWidget(defaults);
    buttons->addStretch(1);
    buttons->addWidget(revert_);
    buttons->addWidget(save_);
    column->addLayout(buttons);
    resize(Theme::size(QStringLiteral("size.shortcuts.width")), Theme::size(QStringLiteral("size.shortcuts.height")));
    rebuild();
}

void ShortcutsDialog::rebuild() {
    list_->clear();
    const QString filter = search_->text().trimmed();
    for (const QString& group : {QStringLiteral("Menus"), QStringLiteral("Canvas & Layers")}) {
        auto* heading = new QTreeWidgetItem(list_, {tr(group.toUtf8().constData())});
        heading->setFirstColumnSpanned(true);
        heading->setFlags(Qt::ItemIsEnabled);
        QFont font = heading->font(0);
        font.setBold(true);
        heading->setFont(0, font);
        int shown = 0;
        for (const Shortcuts::Entry& entry : shortcuts_->entries()) {
            if (entry.group != group || (!filter.isEmpty() && !entry.title.contains(filter, Qt::CaseInsensitive))) continue;
            auto* item = new QTreeWidgetItem(list_, {entry.title});
            item->setFlags(Qt::ItemIsEnabled);
            const QList<QKeySequence> keys = shortcuts_->keys(entry, draft_);
            auto* recorder = new QPushButton(recording_ == entry.id ? tr("Press keys…") : label(keys.value(0)), list_);
            recorder->setObjectName(QStringLiteral("ShortcutRecorder"));
            recorder->setProperty("entry", entry.id);
            recorder->installEventFilter(this);
            connect(recorder, &QPushButton::clicked, this, [this, recorder, id = entry.id] {
                recording_ = id;
                recorder->setText(tr("Press keys…"));
                recorder->setFocus();
            });
            list_->setItemWidget(item, 1, recorder);
            ++shown;
        }
        if (!shown) delete heading;
    }
    refreshState();
}

void ShortcutsDialog::refreshState() {
    const QString problem = shortcuts_->problem(draft_);
    problem_->setText(problem);
    problem_->setVisible(!problem.isEmpty());
    save_->setEnabled(recording_.isEmpty() && draft_ != shortcuts_->overrides() && problem.isEmpty());
    revert_->setEnabled(!recording_.isEmpty() || draft_ != shortcuts_->overrides());
}

bool ShortcutsDialog::eventFilter(QObject* watched, QEvent* event) {
    auto* recorder = qobject_cast<QPushButton*>(watched);
    if (!recorder || event->type() != QEvent::KeyPress || recording_ != recorder->property("entry").toString())
        return QDialog::eventFilter(watched, event);
    auto* key = static_cast<QKeyEvent*>(event);
    const int code = key->key();
    if (code == Qt::Key_Shift || code == Qt::Key_Control || code == Qt::Key_Alt || code == Qt::Key_Meta) return true;
    if ((code == Qt::Key_Backspace || code == Qt::Key_Delete) && key->modifiers() == Qt::NoModifier) {
        record(recording_, QKeySequence());
        return true;
    }
    if (code == Qt::Key_Escape && key->modifiers() == Qt::NoModifier) {
        recording_.clear();
        rebuild();
        return true;
    }
    record(recording_, QKeySequence(key->keyCombination()));
    return true;
}

void ShortcutsDialog::record(const QString& id, const QKeySequence& keys) {
    const auto entry = std::find_if(shortcuts_->entries().cbegin(), shortcuts_->entries().cend(), [&](const Shortcuts::Entry& e) { return e.id == id; });
    if (entry == shortcuts_->entries().cend()) return;
    // Back to its default: no override needed.
    if (entry->defaults.value(0) == keys && entry->defaults.size() <= 1) draft_.remove(id);
    else draft_.insert(id, keys);
    recording_.clear();
    rebuild();
}

void ShortcutsDialog::saveChanges() {
    if (!shortcuts_->problem(draft_).isEmpty()) return;
    shortcuts_->save(draft_);
    refreshState();
    accept();
}

} // namespace pe
