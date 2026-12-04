#pragma once

#include <QDateTime>
#include <QString>

class QWidget;

namespace pe {

// File › Open Autosave, and opening a .comp1: the backups in an autosave file, newest first, with when each was made.
// The id of the one picked, or empty when cancelled or there are none.
QString pickAutosave(QWidget* parent, const QString& archivePath);

// A short, local way to say when a backup was made: "Today 14:32", "Yesterday 09:05", or the date.
QString autosaveTimeText(const QDateTime& savedAt);

} // namespace pe
