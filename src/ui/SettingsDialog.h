#pragma once

#include <QDialog>
#include <QList>

#include <functional>

class QCheckBox;
class QLabel;
class QStackedWidget;
class QToolButton;

namespace pe {

class Shortcuts;
class Updater;

// Edit › Settings… (CompositorSettingsView.swift): General (appearance, canvas navigation, Allow MCP control and connecting AI apps),
// Shortcuts (the keyboard shortcuts list) and Updates, picked from the row of tabs along the top.
class SettingsDialog : public QDialog {
    Q_OBJECT
public:
    SettingsDialog(Shortcuts* shortcuts, Updater* updater, QWidget* parent = nullptr);
    void showPage(int index);
    int page() const;
    // Reads the AI apps' settings again (as on coming back to the window).
    void refreshConnections();

protected:
    void changeEvent(QEvent* event) override;

private:
    QWidget* buildGeneral();
    QWidget* buildUpdates(Updater* updater);
    QStackedWidget* pages_ = nullptr;
    QList<QToolButton*> tabs_;
    QCheckBox* allow_ = nullptr;
    QLabel* problem_ = nullptr;
    QLabel* offNote_ = nullptr;
    QList<std::function<void()>> syncs_;
};

} // namespace pe
