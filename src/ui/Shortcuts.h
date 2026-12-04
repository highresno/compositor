#pragma once

#include <QDialog>
#include <QKeySequence>
#include <QList>
#include <QMap>
#include <QPointer>

class QAction;
class QLabel;
class QLineEdit;
class QPushButton;
class QTreeWidget;
class QMainWindow;

namespace pe {

// Edit › Keyboard Shortcuts (KeyboardShortcuts.swift): every menu command and window key, each with its default and
// the person's own choice, kept in the settings and applied to the actions themselves. Keys that act inside the canvas
// (brush size, nudging, opacity digits, text editing) and mouse gestures stay fixed, as the dialog says.
class Shortcuts {
public:
    struct Entry {
        QString id;    // Stable: "Menus:Edit/Undo", "Canvas & Layers:Brush tool".
        QString title; // As listed: "Edit › Undo".
        QString group; // "Menus" or "Canvas & Layers".
        QList<QKeySequence> defaults;
        QPointer<QAction> action;
    };

    // Collects the window's menu commands and its own keyed actions, notes their defaults, and applies the saved choices.
    void attach(QMainWindow* window);
    const QList<Entry>& entries() const { return entries_; }
    // The person's choices: an empty sequence removes an action's key.
    QMap<QString, QKeySequence> overrides() const { return overrides_; }
    void save(const QMap<QString, QKeySequence>& overrides);
    // The keys an entry has with `overrides` applied.
    QList<QKeySequence> keys(const Entry& entry, const QMap<QString, QKeySequence>& overrides) const;
    // A key used by two commands, said in a sentence; empty when there's none.
    QString problem(const QMap<QString, QKeySequence>& overrides) const;

    static constexpr const char* settingsKey = "keyboardShortcuts/v1";

private:
    void apply();
    QList<Entry> entries_;
    QMap<QString, QKeySequence> overrides_;
};

// The list itself: search, click a shortcut and press its new keys, or clear it; Save, Revert Changes, Restore Defaults.
class ShortcutsDialog : public QDialog {
    Q_OBJECT
public:
    ShortcutsDialog(Shortcuts* shortcuts, QWidget* parent = nullptr);

    // For tests: record `keys` for the entry `id`, as a click and a key press would.
    void record(const QString& id, const QKeySequence& keys);
    void saveChanges();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void rebuild();
    void refreshState();

    Shortcuts* shortcuts_;
    QMap<QString, QKeySequence> draft_;
    QString recording_;
    QLineEdit* search_ = nullptr;
    QTreeWidget* list_ = nullptr;
    QLabel* problem_ = nullptr;
    QPushButton* save_ = nullptr;
    QPushButton* revert_ = nullptr;
};

} // namespace pe
