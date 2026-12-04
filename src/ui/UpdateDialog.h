#pragma once

#include "app/Updater.h"

#include <QDialog>

class QCheckBox;
class QPushButton;
class QVBoxLayout;

namespace pe {

// The window an available update is offered in: the app icon, the new version against the installed one, and a short
// "What's new" sorted into New, Improved and Fixed (with every build since the installed one folded in), the first few
// lines shown and the rest a click away, plus a link to the release's full notes. Install Update, Remind Me Later and
// Skip This Version answer it; closing it is Later.
class UpdateDialog : public QDialog {
    Q_OBJECT
public:
    UpdateDialog(const UpdateItem& item, const QString& installed, const QString& channel, bool switching,
                 bool installsAutomatically, QWidget* parent = nullptr);

    Updater::Choice choice() const { return choice_; }
    bool installsAutomatically() const;

private:
    void buildNotes(QVBoxLayout* layout, const UpdateItem& item);

    Updater::Choice choice_ = Updater::Choice::Later;
    QCheckBox* automatic_ = nullptr;
};

} // namespace pe
