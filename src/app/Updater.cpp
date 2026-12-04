#include "app/Updater.h"

#include "app/Brand.h"
#include "ui/UpdateDialog.h"

#include <QCheckBox>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QProcess>
#include <QProgressDialog>
#include <QPushButton>
#include <QSaveFile>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QVersionNumber>
#include <QXmlStreamReader>

#include <algorithm>

#if defined(Q_OS_WIN)
#include <windows.h>
#include <softpub.h>
#include <wincrypt.h>
#include <wintrust.h>
#endif

namespace pe {

namespace {

const QString sparkle = QStringLiteral("http://www.andymatuschak.org/xml-namespaces/sparkle");
const QString automaticKey = QStringLiteral("updates/automaticChecks");
const QString downloadKey = QStringLiteral("updates/automaticDownloads");
const QString skippedKey = QStringLiteral("updates/skippedVersion");
const QString lastCheckKey = QStringLiteral("updates/lastCheck");
const QString channelKey = QStringLiteral("updates/channel");
const QString switchingKey = QStringLiteral("updates/switchingChannel");

bool newer(const QString& candidate, const QString& current) {
    return QVersionNumber::compare(QVersionNumber::fromString(candidate), QVersionNumber::fromString(current)) > 0;
}

#if defined(Q_OS_WIN)
// The publisher a file is signed by, when Windows trusts its signature; empty otherwise.
QString signer(const QString& path) {
    const std::wstring file = QDir::toNativeSeparators(path).toStdWString();
    WINTRUST_FILE_INFO info{};
    info.cbStruct = sizeof(info);
    info.pcwszFilePath = file.c_str();
    WINTRUST_DATA data{};
    data.cbStruct = sizeof(data);
    data.dwUIChoice = WTD_UI_NONE;
    data.fdwRevocationChecks = WTD_REVOKE_NONE;
    data.dwUnionChoice = WTD_CHOICE_FILE;
    data.pFile = &info;
    data.dwStateAction = WTD_STATEACTION_VERIFY;
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    const LONG status = WinVerifyTrust(nullptr, &action, &data);
    QString name;
    if (status == ERROR_SUCCESS) {
        if (CRYPT_PROVIDER_DATA* provider = WTHelperProvDataFromStateData(data.hWVTStateData))
            if (CRYPT_PROVIDER_SGNR* signerInfo = WTHelperGetProvSignerFromChain(provider, 0, FALSE, 0))
                if (signerInfo->csCertChain > 0 && signerInfo->pasCertChain[0].pCert) {
                    wchar_t buffer[512] = {};
                    CertGetNameStringW(signerInfo->pasCertChain[0].pCert, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, buffer, 512);
                    name = QString::fromWCharArray(buffer);
                }
    }
    data.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(nullptr, &action, &data);
    return name;
}
#endif

} // namespace

Updater::Updater(QWidget* window, QObject* parent) : QObject(parent), window_(window) {
    feed_ = QUrl(channel().feed);
}

const QList<UpdateChannel>& Updater::channels() { return Brand::current().updateChannels; }

UpdateChannel Updater::channel() {
    // Nothing chosen yet: the channel this build came from.
    const QString saved = QSettings().value(channelKey, QStringLiteral(PE_UPDATE_CHANNEL)).toString();
    for (const UpdateChannel& c : channels())
        if (c.id == saved) return c;
    return channels().isEmpty() ? UpdateChannel() : channels().first();
}

void Updater::setChannel(const QString& id) {
    if (id == channel().id) return;
    for (const UpdateChannel& c : channels())
        if (c.id == id) {
            QSettings settings;
            settings.setValue(channelKey, id);
            settings.remove(skippedKey);
            settings.remove(lastCheckKey); // So the daily check looks at once.
            settings.setValue(switchingKey, true);
            feed_ = QUrl(c.feed);
            return;
        }
}

bool Updater::switchingChannel() { return QSettings().value(switchingKey, false).toBool(); }

QString Updater::currentVersion() {
    const QString version = QCoreApplication::applicationVersion();
    return version.isEmpty() ? QStringLiteral(PE_VERSION) : version;
}

QString Updater::systemName() {
#if defined(Q_OS_WIN)
    return QStringLiteral("windows");
#elif defined(Q_OS_MACOS)
    return QStringLiteral("macos");
#else
    return QStringLiteral("linux");
#endif
}

std::optional<UpdateItem> Updater::newest(const QByteArray& appcast, const QString& current, const QString& system, bool switching) {
    QXmlStreamReader xml(appcast);
    QList<UpdateItem> usable; // This system's items, in feed order.
    std::optional<UpdateItem> item;
    QString itemSystem;
    while (!xml.atEnd()) {
        xml.readNext();
        if (xml.isStartElement()) {
            const QStringView name = xml.name();
            if (name == QLatin1String("item")) {
                item = UpdateItem();
                itemSystem.clear();
            } else if (item && xml.namespaceUri() == sparkle && name == QLatin1String("version")) {
                item->version = xml.readElementText().trimmed();
            } else if (item && xml.namespaceUri() == sparkle && name == QLatin1String("shortVersionString")) {
                item->shownVersion = xml.readElementText().trimmed();
            } else if (item && xml.namespaceUri() == sparkle && name == QLatin1String("releaseNotesLink")) {
                const QUrl link(xml.readElementText().trimmed());
                if (link.scheme() == QLatin1String("https")) item->notesLink = link;
            } else if (item && name == QLatin1String("changes")) {
                for (const QString& line : xml.readElementText().split(QLatin1Char('\n')))
                    if (!line.trimmed().isEmpty()) item->changes.append(line.trimmed());
            } else if (item && name == QLatin1String("enclosure")) {
                const QXmlStreamAttributes attributes = xml.attributes();
                item->download = QUrl(attributes.value(QLatin1String("url")).toString());
                item->length = attributes.value(QLatin1String("length")).toLongLong();
                item->sha256 = attributes.value(sparkle, QLatin1String("sha256")).toString().toLatin1().toLower();
                itemSystem = attributes.value(sparkle, QLatin1String("os")).toString();
                if (item->version.isEmpty()) item->version = attributes.value(sparkle, QLatin1String("version")).toString();
                if (item->shownVersion.isEmpty())
                    item->shownVersion = attributes.value(sparkle, QLatin1String("shortVersionString")).toString();
            }
        } else if (xml.isEndElement() && xml.name() == QLatin1String("item") && item) {
            if (item->shownVersion.isEmpty()) item->shownVersion = item->version;
            // Only this system's installers, from a secure address, with a checksum to hold them to.
            if (itemSystem == system && item->download.scheme() == QLatin1String("https") && item->sha256.size() == 64)
                usable.append(*item);
            item.reset();
        }
    }
    std::optional<UpdateItem> best;
    for (const UpdateItem& candidate : usable) {
        const bool wanted = switching ? QVersionNumber::fromString(candidate.version) != QVersionNumber::fromString(current)
                                      : newer(candidate.version, current);
        if (wanted && (!best || newer(candidate.version, best->version))) best = candidate;
    }
    // A switch of channel shows only what the offered build says: the builds between are another line of releases.
    if (!best || switching) return best;
    // Everything between the installed version and the offered one, newest first, each change once.
    QList<const UpdateItem*> between;
    for (const UpdateItem& candidate : usable)
        if (newer(candidate.version, current) && !newer(candidate.version, best->version)) between.append(&candidate);
    std::stable_sort(between.begin(), between.end(), [](const UpdateItem* a, const UpdateItem* b) { return newer(a->version, b->version); });
    QStringList changes;
    QSet<QString> seen;
    QSet<QString> versions;
    for (const UpdateItem* build : between) {
        versions.insert(QVersionNumber::fromString(build->version).toString());
        for (const QString& change : build->changes) {
            const QString key = change.simplified().toLower();
            if (seen.contains(key)) continue;
            seen.insert(key);
            changes.append(change);
        }
    }
    best->changes = changes;
    best->builds = qMax(1, int(versions.size()));
    return best;
}

QList<ReleaseNote> Updater::releaseNotes(const QStringList& changes) {
    static const QList<std::pair<QString, ReleaseNote::Kind>> words = {
        {QStringLiteral("new"), ReleaseNote::Kind::New},
        {QStringLiteral("improved"), ReleaseNote::Kind::Improved},
        {QStringLiteral("fixed"), ReleaseNote::Kind::Fixed},
    };
    QList<ReleaseNote> notes;
    for (const QString& line : changes) {
        ReleaseNote note;
        note.text = line.trimmed();
        const qsizetype colon = note.text.indexOf(QLatin1Char(':'));
        if (colon > 0) {
            const QString word = note.text.left(colon).trimmed().toLower();
            for (const auto& [name, kind] : words)
                if (word == name) {
                    note.kind = kind;
                    note.text = note.text.mid(colon + 1).trimmed();
                    break;
                }
        }
        if (!note.text.isEmpty()) notes.append(note);
    }
    std::stable_sort(notes.begin(), notes.end(), [](const ReleaseNote& a, const ReleaseNote& b) { return int(a.kind) < int(b.kind); });
    return notes;
}

bool Updater::matches(const QString& file, const UpdateItem& item) {
    QFile in(file);
    if (!in.open(QIODevice::ReadOnly) || (item.length > 0 && in.size() != item.length)) return false;
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&in)) return false;
    return hash.result().toHex() == item.sha256;
}

QDateTime Updater::lastChecked() { return QSettings().value(lastCheckKey).toDateTime(); }
bool Updater::checksAutomatically() const { return QSettings().value(automaticKey, true).toBool(); }
void Updater::setChecksAutomatically(bool on) { QSettings().setValue(automaticKey, on); }
bool Updater::downloadsAutomatically() const { return QSettings().value(downloadKey, false).toBool(); }
void Updater::setDownloadsAutomatically(bool on) { QSettings().setValue(downloadKey, on); }

bool Updater::managedByLauncher() {
    return QFileInfo::exists(QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("launcher-managed.json")));
}

void Updater::checkIfDue() {
    if (managedByLauncher()) return;
    if (!feed_.isValid() || feed_.isEmpty() || !checksAutomatically()) return;
    const QDateTime last = QSettings().value(lastCheckKey).toDateTime();
    if (last.isValid() && last.secsTo(QDateTime::currentDateTimeUtc()) < 24 * 60 * 60) return;
    QSettings().setValue(lastCheckKey, QDateTime::currentDateTimeUtc());
    if (!network_) network_ = new QNetworkAccessManager(this);
    QNetworkReply* reply = network_->get(QNetworkRequest(feed_));
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        // A quiet check stays quiet when the feed can't be reached.
        if (reply->error() == QNetworkReply::NoError) handle(reply->readAll(), true);
        else emit finished();
    });
}

void Updater::checkNow(std::optional<QByteArray> appcast) {
    if (appcast) return handle(*appcast, false);
    if (managedByLauncher()) {
        tell(tr("Check for Updates"), tr("This copy of %1 was installed by the Launcher. Open the Launcher to get newer versions.")
                                          .arg(Brand::current().displayName));
        return emit finished();
    }
    if (!feed_.isValid() || feed_.isEmpty()) {
        tell(tr("Check for Updates"), tr("Updates aren’t set up for this build."));
        return emit finished();
    }
    if (busy_) return;
    busy_ = true;
    if (!network_) network_ = new QNetworkAccessManager(this);
    QNetworkReply* reply = network_->get(QNetworkRequest(feed_));
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        busy_ = false;
        if (reply->error() != QNetworkReply::NoError) {
            tell(tr("Check for Updates"), tr("The update feed couldn’t be reached: %1").arg(reply->errorString()));
            return emit finished();
        }
        QSettings().setValue(lastCheckKey, QDateTime::currentDateTimeUtc());
        handle(reply->readAll(), false);
    });
}

void Updater::handle(const QByteArray& appcast, bool quiet) {
    const bool switching = switchingChannel();
    // A switch is settled by the first feed read on the new channel, whatever is chosen.
    QSettings().remove(switchingKey);
    const std::optional<UpdateItem> item = newest(appcast, currentVersion(), systemName(), switching);
    offeredSwitch_ = switching && item && !newer(item->version, currentVersion());
    const QString name = Brand::current().displayName;
    if (!item || (quiet && QSettings().value(skippedKey).toString() == item->version)) {
        if (!quiet) tell(tr("You’re up to date!"), tr("%1 %2 is the newest version available.").arg(name, currentVersion()));
        return emit finished();
    }
    lastOffer_ = item;
    const Choice choice = quiet && downloadsAutomatically() ? Choice::Install : offer(*item);
    if (choice == Choice::Skip) QSettings().setValue(skippedKey, item->version);
    if (choice == Choice::Install) install(*item);
    emit finished();
}

Updater::Choice Updater::offer(const UpdateItem& item) {
    if (answer_) return answer_(item);
    UpdateDialog dialog(item, currentVersion(), channel().name, offeredSwitch_, downloadsAutomatically(), window_);
    dialog.exec();
    setDownloadsAutomatically(dialog.installsAutomatically());
    return dialog.choice();
}

void Updater::install(const UpdateItem& item) {
    if (!network_) network_ = new QNetworkAccessManager(this);
    const QString folder = QStandardPaths::writableLocation(QStandardPaths::TempLocation);
    const QString target = QDir(folder).filePath(QFileInfo(item.download.path()).fileName());
    auto* progress = new QProgressDialog(tr("Downloading the update…"), tr("Cancel"), 0, 100, window_);
    progress->setWindowTitle(tr("Software Update"));
    progress->setAttribute(Qt::WA_DeleteOnClose);
    progress->setMinimumDuration(0);
    QNetworkReply* reply = network_->get(QNetworkRequest(item.download));
    connect(progress, &QProgressDialog::canceled, reply, &QNetworkReply::abort);
    connect(reply, &QNetworkReply::downloadProgress, progress, [progress](qint64 got, qint64 total) {
        if (total > 0) progress->setValue(int(got * 100 / total));
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, progress, item, target] {
        reply->deleteLater();
        progress->close();
        if (reply->error() == QNetworkReply::OperationCanceledError) return;
        if (reply->error() != QNetworkReply::NoError) {
            tell(tr("Software Update"), tr("The update couldn’t be downloaded: %1").arg(reply->errorString()));
            return;
        }
        QSaveFile out(target);
        if (!out.open(QIODevice::WriteOnly) || out.write(reply->readAll()) < 0 || !out.commit()) {
            tell(tr("Software Update"), tr("The update couldn’t be saved to %1.").arg(QDir::toNativeSeparators(target)));
            return;
        }
        if (!matches(target, item)) {
            QFile::remove(target);
            tell(tr("Software Update"), tr("The downloaded update didn’t match what the feed describes, so it wasn’t installed."));
            return;
        }
#if defined(Q_OS_WIN)
        // A signed copy only takes an installer signed by the same publisher. An unsigned copy (built without a
        // certificate) takes what its feed describes: the same HTTPS source and SHA-256 that it came from.
        const QString ours = signer(QCoreApplication::applicationFilePath());
        const QString theirs = signer(target);
        if (!ours.isEmpty() && ours != theirs) {
            QFile::remove(target);
            tell(tr("Software Update"), tr("The update isn’t signed by the same publisher as this copy, so it wasn’t installed."));
            return;
        }
        if (QProcess::startDetached(target, {QStringLiteral("/SILENT"), QStringLiteral("/RESTARTAPPLICATIONS")})) {
            if (window_) window_->close();
            QCoreApplication::quit();
        } else {
            tell(tr("Software Update"), tr("The installer couldn’t be started."));
        }
#else
        // Elsewhere the package goes where the system's own tools install it from.
        QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(target).absolutePath()));
        tell(tr("Software Update"), tr("The update is in %1. Install it with your system’s package tools.").arg(QDir::toNativeSeparators(target)));
#endif
    });
}

void Updater::tell(const QString& title, const QString& message) {
    if (notice_) return notice_(message);
    QMessageBox::information(window_, title, message);
}

} // namespace pe
