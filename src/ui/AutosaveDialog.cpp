#include "ui/AutosaveDialog.h"

#include "document/Autosave.h"
#include "theme/Theme.h"

#include <QDialog>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QLabel>
#include <QListWidget>
#include <QLocale>
#include <QMessageBox>
#include <QPushButton>
#include <QVBoxLayout>

namespace pe {

namespace {
int token(const char* key) { return int(Theme::size(QStringLiteral("size.") + QString::fromLatin1(key))); }
} // namespace

QString autosaveTimeText(const QDateTime& savedAt) {
    const QDateTime local = savedAt.toLocalTime();
    const QDate today = QDate::currentDate();
    const QString time = QLocale().toString(local.time(), QLocale::ShortFormat);
    if (local.date() == today) return QObject::tr("Today %1").arg(time);
    if (local.date() == today.addDays(-1)) return QObject::tr("Yesterday %1").arg(time);
    return QLocale().toString(local, QLocale::ShortFormat);
}

QString pickAutosave(QWidget* parent, const QString& archivePath) {
    const Autosave::ArchiveIndex index = Autosave::list(archivePath);
    const QString name = QFileInfo(Autosave::projectPathFor(archivePath)).completeBaseName();
    if (!index.error.isEmpty() || index.backups.isEmpty()) {
        QMessageBox::warning(parent, QObject::tr("No autosaves to open"),
                             index.error.isEmpty() ? QObject::tr("“%1” has no autosaves yet.").arg(name) : index.error);
        return {};
    }

    QDialog dialog(parent);
    dialog.setObjectName(QStringLiteral("AutosaveDialog"));
    dialog.setWindowTitle(QObject::tr("Open Autosave"));
    dialog.setFixedWidth(token("autosave.width"));
    auto* column = new QVBoxLayout(&dialog);
    const int padding = token("autosave.padding");
    column->setContentsMargins(padding, padding, padding, padding);
    column->setSpacing(token("autosave.spacing"));

    auto* heading = new QLabel(QObject::tr("Autosaves of “%1”").arg(name), &dialog);
    QFont font = heading->font();
    font.setWeight(QFont::DemiBold);
    heading->setFont(font);
    column->addWidget(heading);
    auto* note = new QLabel(QObject::tr("The autosave opens as “%1”. Your saved project isn't changed until you save.")
                                .arg(QFileInfo(Autosave::projectPathFor(archivePath)).fileName()),
                            &dialog);
    note->setObjectName(QStringLiteral("Secondary"));
    note->setWordWrap(true);
    column->addWidget(note);

    auto* list = new QListWidget(&dialog);
    list->setObjectName(QStringLiteral("AutosaveList"));
    list->setFixedHeight(token("autosave.listHeight"));
    for (const Autosave::Backup& backup : index.backups) {
        auto* item = new QListWidgetItem(autosaveTimeText(backup.savedAt), list);
        item->setData(Qt::UserRole, backup.id);
        item->setToolTip(QLocale().toString(backup.savedAt.toLocalTime(), QLocale::LongFormat));
    }
    list->setCurrentRow(0);
    column->addWidget(list);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Open | QDialogButtonBox::Cancel, &dialog);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(list, &QListWidget::itemDoubleClicked, &dialog, &QDialog::accept);
    column->addWidget(buttons);

    if (dialog.exec() != QDialog::Accepted || !list->currentItem()) return {};
    return list->currentItem()->data(Qt::UserRole).toString();
}

} // namespace pe
