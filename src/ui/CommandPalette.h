#pragma once

#include <QFrame>
#include <optional>
#include <QPointer>
#include <functional>

class QLineEdit;
class QListWidget;
class QMenuBar;

namespace pe {

// One thing the palette can run: a menu command or a tool (CommandPalette.swift).
struct CommandEntry {
    QString title;    // Its full path, as shown and searched: "Filter › Gaussian Blur…".
    QString shortcut; // Its key as menus show it, or empty.
    bool enabled = true;
    bool on = false;  // A checked toggle.
    std::function<void()> perform;
};

// Fuzzy matching as launchers do it: the query's letters in order, scoring more at the start of a word and more again
// right after the previous match. A whole phrase at a word's start ranks first, then its words starting words in
// order, then the phrase inside a word, then the letters scattered as an abbreviation ("gb" for Gaussian Blur).
namespace CommandSearch {
std::optional<int> score(const QString& query, const QString& title);
// The matches, best first, enabled ones ahead; with no query, all of them in menu order, enabled first.
QList<CommandEntry> rank(const QList<CommandEntry>& entries, const QString& query);
// Every menu item that does something, with its path ("Layer › Rename Layer…"), skipping the menus named.
QList<CommandEntry> menuEntries(QMenuBar* bar, const QStringList& skipping);
} // namespace CommandSearch

// Search Commands (Ctrl+Space): a search field over the ranked commands. Up and Down choose, Return runs, Esc closes; a
// click elsewhere puts it away.
class CommandPalette : public QFrame {
    Q_OBJECT
public:
    explicit CommandPalette(QWidget* parent);
    void open(const QList<CommandEntry>& entries);
    QLineEdit* field() const { return field_; }
    QListWidget* list() const { return list_; }
    QList<CommandEntry> results() const { return results_; }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void search();
    void run(int row);
    QList<CommandEntry> entries_, results_;
    QLineEdit* field_ = nullptr;
    QListWidget* list_ = nullptr;
};

} // namespace pe
