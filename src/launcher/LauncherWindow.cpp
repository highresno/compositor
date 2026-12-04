#include "launcher/LauncherWindow.h"

#include "app/Brand.h"
#include "icons/IconProvider.h"
#include "launcher/Installer.h"
#include "launcher/LocalBuild.h"
#include "theme/Theme.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTime>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>

namespace pe::launcher {

namespace {

const QString folderKey = QStringLiteral("library/folder");
const QString keepOlderKey = QStringLiteral("library/keepOlder");
const QString developerKey = QStringLiteral("developer/enabled");
const QString repositoryKey = QStringLiteral("developer/repository");
const QString branchKey = QStringLiteral("developer/branch");
const QString chosenLineKey = QStringLiteral("window/selected");

int token(const char* key) { return Theme::size(QStringLiteral("size.") + QString::fromLatin1(key)); }

QString megabytes(qint64 bytes) {
    return QStringLiteral("%1 MB").arg(QLocale().toString(double(bytes) / (1024.0 * 1024.0), 'f', bytes < 10 * 1024 * 1024 ? 1 : 0));
}

QString dateText(const QDateTime& when) {
    if (!when.isValid()) return {};
    const QDateTime local = when.toLocalTime();
    if (local.date() == QDate::currentDate()) return QObject::tr("today %1").arg(QLocale().toString(local.time(), QStringLiteral("HH:mm")));
    return QLocale().toString(local.date(), QStringLiteral("d MMM yyyy"));
}

QLabel* label(const QString& text, const char* name, QWidget* parent) {
    auto* l = new QLabel(text, parent);
    l->setObjectName(QString::fromLatin1(name));
    return l;
}

// A one-line label that gives up width before anything else in its row, ending in … when it must.
class ElidedLabel : public QLabel {
public:
    using QLabel::QLabel;
    QSize minimumSizeHint() const override { return {24, QLabel::minimumSizeHint().height()}; }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        const QString shown = fontMetrics().elidedText(text(), Qt::ElideRight, contentsRect().width());
        painter.setPen(palette().color(foregroundRole()));
        painter.drawText(contentsRect(), int(alignment()), shown);
    }
};

QString cacheFolder() {
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)).filePath(QStringLiteral("cache"));
}

// Gone from the window at once (and from findChildren), deleted once the event that led here is handled.
void discard(QWidget* widget) {
    widget->hide();
    widget->setParent(nullptr);
    widget->deleteLater();
}

void repolish(QWidget* widget) {
    widget->style()->unpolish(widget);
    widget->style()->polish(widget);
}

} // namespace

QString Entry::key() const { return line == Line::PullRequest ? QStringLiteral("pr-%1").arg(pullRequest) : lineId(line); }

QString Entry::heading() const {
    if (available) return available->heading();
    if (!installed.isEmpty()) return installed.first().heading();
    Build b;
    b.line = line;
    b.pullRequest = pullRequest;
    return b.heading();
}

bool Entry::updateAvailable() const {
    if (!available || installed.isEmpty()) return false;
    const bool have = std::any_of(installed.cbegin(), installed.cend(), [&](const Build& b) { return b.id == available->id; });
    return !have && Catalog::newer(available->version, installed.first().version);
}

QList<Entry> LauncherWindow::entries(const QList<Build>& catalog, const QList<Build>& installed, bool catalogKnown) {
    Q_UNUSED(catalogKnown);
    QList<Entry> out{Entry{Line::Stable, 0, std::nullopt, {}}, Entry{Line::Experimental, 0, std::nullopt, {}}};
    auto find = [&](Line line, int pr) -> Entry& {
        for (Entry& e : out)
            if (e.line == line && (line != Line::PullRequest || e.pullRequest == pr)) return e;
        out.append(Entry{line, pr, std::nullopt, {}});
        return out.last();
    };
    for (const Build& b : Catalog::newestOfEach(catalog)) find(b.line, b.pullRequest).available = b;
    for (const Build& b : installed) find(b.line, b.pullRequest).installed.append(b);
    std::stable_sort(out.begin(), out.end(), [](const Entry& a, const Entry& b) {
        if (a.line != b.line) return a.line < b.line;
        return a.pullRequest > b.pullRequest;
    });
    return out;
}

QString LauncherWindow::releasesUrl() {
    return QStringLiteral("https://api.github.com/repos/%1/releases").arg(Brand::current().repository);
}

LauncherWindow::LauncherWindow(QWidget* parent) : LauncherWindow(Options(), parent) {}

LauncherWindow::LauncherWindow(Options options, QWidget* parent) : QWidget(parent), options_(std::move(options)) {
    setObjectName(QStringLiteral("LauncherRoot"));
    setWindowTitle(tr("%1 Launcher").arg(Brand::current().displayName));
    setWindowIcon(Brand::appIcon());
    resize(token("launcher.width"), token("launcher.height"));
    setMinimumSize(720, 460);

    QString folder = options_.libraryFolder;
    if (folder.isEmpty()) folder = QSettings().value(folderKey, Library::defaultFolder()).toString();
    QDir().mkpath(folder);
    library_ = std::make_unique<Library>(folder);
    network_ = new QNetworkAccessManager(this);
    makeInstaller();
    localBuild_ = new LocalBuild(this);

    buildInterface();
    entries_ = entries({}, library_->installed(), false);
    selected_ = QSettings().value(chosenLineKey).toString();
    rebuildList();

    if (options_.useNetwork) {
        // What GitHub listed last time, at once; then the current list.
        QFile releases(QDir(cacheFolder()).filePath(QStringLiteral("releases.json")));
        QFile latest(QDir(cacheFolder()).filePath(QStringLiteral("latest.json")));
        if (releases.open(QIODevice::ReadOnly)) {
            const QByteArray cachedLatest = latest.open(QIODevice::ReadOnly) ? latest.readAll() : QByteArray();
            setReleases(releases.readAll(), cachedLatest);
        }
        refreshTimer_ = new QTimer(this);
        refreshTimer_->setInterval(30 * 60 * 1000);
        connect(refreshTimer_, &QTimer::timeout, this, &LauncherWindow::refresh);
        refreshTimer_->start();
        QTimer::singleShot(0, this, &LauncherWindow::refresh);
    }
}

void LauncherWindow::makeInstaller() {
    installer_ = new Installer(library_.get(), network_, this);
    connect(installer_, &Installer::progress, this, [this](const QString& id, qint64 received, qint64 total) {
        progress_[id] = {received, total};
        updateRow(installing_.value(id));
    });
    connect(installer_, &Installer::finished, this, &LauncherWindow::installFinished);
}

LauncherWindow::~LauncherWindow() {
    for (const QString& id : installing_.keys()) installer_->cancel(id);
}

// --- Interface ----------------------------------------------------------------------------------------------------

void LauncherWindow::buildInterface() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    auto* header = new QWidget(this);
    header->setObjectName(QStringLiteral("LauncherHeader"));
    auto* top = new QHBoxLayout(header);
    const int padding = token("launcher.padding");
    top->setContentsMargins(padding, 0, padding - 6, 0);
    top->setSpacing(token("launcher.spacing"));
    auto* icon = new QLabel(header);
    icon->setPixmap(Brand::appIcon().pixmap(20, 20));
    top->addWidget(icon);
    top->addWidget(label(tr("%1 Launcher").arg(Brand::current().displayName), "LauncherTitle", header));
    top->addSpacing(token("launcher.sectionGap"));

    auto* tabs = new QWidget(header);
    tabs->setObjectName(QStringLiteral("SegmentedControl"));
    auto* tabRow = new QHBoxLayout(tabs);
    tabRow->setContentsMargins(2, 2, 2, 2);
    tabRow->setSpacing(2);
    versionsTab_ = new QPushButton(tr("Versions"), tabs);
    buildTab_ = new QPushButton(tr("Build locally"), tabs);
    for (QPushButton* tab : {versionsTab_, buildTab_}) {
        tab->setObjectName(QStringLiteral("SegmentButton"));
        tab->setCheckable(true);
        tab->setAutoExclusive(true);
        tabRow->addWidget(tab);
    }
    versionsTab_->setChecked(true);
    top->addWidget(tabs);
    top->addStretch(1);

    refreshButton_ = new QToolButton(header);
    refreshButton_->setObjectName(QStringLiteral("LauncherHeaderButton"));
    refreshButton_->setIcon(Icons::get(Icon::Refresh));
    refreshButton_->setToolTip(tr("Check GitHub for new versions"));
    connect(refreshButton_, &QToolButton::clicked, this, &LauncherWindow::refresh);
    refreshButton_->setEnabled(options_.useNetwork);
    top->addWidget(refreshButton_);
    auto* settings = new QToolButton(header);
    settings->setObjectName(QStringLiteral("LauncherHeaderButton"));
    settings->setIcon(Icons::get(Icon::SettingsGeneral));
    settings->setToolTip(tr("Settings"));
    connect(settings, &QToolButton::clicked, this, &LauncherWindow::openSettings);
    top->addWidget(settings);
    root->addWidget(header);

    auto* line = new QFrame(this);
    line->setObjectName(QStringLiteral("Divider"));
    line->setFixedHeight(1);
    root->addWidget(line);

    pages_ = new QStackedWidget(this);
    pages_->addWidget(buildVersionsPage());
    pages_->addWidget(buildLocalBuildPage());
    root->addWidget(pages_, 1);
    connect(versionsTab_, &QPushButton::clicked, this, [this] { pages_->setCurrentIndex(0); });
    connect(buildTab_, &QPushButton::clicked, this, [this] { pages_->setCurrentIndex(1); });

    auto* footer = new QFrame(this);
    footer->setObjectName(QStringLiteral("Divider"));
    footer->setFixedHeight(1);
    root->addWidget(footer);
    status_ = label(QString(), "LauncherStatus", this);
    status_->setContentsMargins(padding, 6, padding, 6);
    root->addWidget(status_);

    applyDeveloperMode();
}

QWidget* LauncherWindow::buildVersionsPage() {
    auto* page = new QWidget(this);
    auto* row = new QHBoxLayout(page);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(0);

    auto* list = new QWidget(page);
    list->setObjectName(QStringLiteral("LauncherList"));
    listLayout_ = new QVBoxLayout(list);
    const int padding = token("launcher.padding");
    listLayout_->setContentsMargins(padding, padding - 6, padding, padding);
    listLayout_->setSpacing(token("launcher.spacing"));
    auto* scroll = new QScrollArea(page);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setWidget(list);
    row->addWidget(scroll, 1);

    auto* divider = new QFrame(page);
    divider->setObjectName(QStringLiteral("Divider"));
    divider->setFixedWidth(1);
    row->addWidget(divider);

    notes_ = new QWidget(page);
    notes_->setObjectName(QStringLiteral("LauncherNotes"));
    notesLayout_ = new QVBoxLayout(notes_);
    notesLayout_->setContentsMargins(padding, padding, padding, padding);
    notesLayout_->setSpacing(token("launcher.spacing"));
    auto* notesScroll = new QScrollArea(page);
    notesScroll->setWidgetResizable(true);
    notesScroll->setFrameShape(QFrame::NoFrame);
    notesScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    notesScroll->setWidget(notes_);
    notesScroll->setFixedWidth(token("launcher.notesWidth"));
    row->addWidget(notesScroll);
    return page;
}

QWidget* LauncherWindow::buildLocalBuildPage() {
    auto* page = new QWidget(this);
    page->setObjectName(QStringLiteral("LauncherBuildPage"));
    auto* column = new QVBoxLayout(page);
    const int padding = token("launcher.padding");
    column->setContentsMargins(padding, padding, padding, padding);
    column->setSpacing(token("launcher.spacing") + 2);

    column->addWidget(label(tr("Build a branch on this computer"), "LauncherNotesTitle", page));
    auto* hint = label(tr("Runs the repository’s one-click build (bygg.bat): it fetches the branch from GitHub, compiles "
                          "what changed and starts the app. The first build sets up the compiler and Qt and takes a "
                          "while; later ones take seconds."),
                       "LauncherHint", page);
    hint->setWordWrap(true);
    column->addWidget(hint);
    column->addSpacing(6);

    column->addWidget(label(tr("Your copy of the repository"), "FieldTitle", page));
    auto* folderRow = new QHBoxLayout;
    repository_ = new QLineEdit(QSettings().value(repositoryKey).toString(), page);
    repository_->setObjectName(QStringLiteral("LauncherRepository"));
    repository_->setPlaceholderText(tr("A folder with a clone of %1").arg(Brand::current().repository));
    connect(repository_, &QLineEdit::editingFinished, this, [this] { QSettings().setValue(repositoryKey, repository_->text()); });
    folderRow->addWidget(repository_, 1);
    auto* choose = new QPushButton(tr("Choose…"), page);
    connect(choose, &QPushButton::clicked, this, [this] {
        const QString folder = QFileDialog::getExistingDirectory(this, tr("The repository’s folder"), repository_->text());
        if (folder.isEmpty()) return;
        repository_->setText(QDir::toNativeSeparators(folder));
        QSettings().setValue(repositoryKey, repository_->text());
    });
    folderRow->addWidget(choose);
    column->addLayout(folderRow);

    column->addWidget(label(tr("Branch"), "FieldTitle", page));
    auto* branchRow = new QHBoxLayout;
    branch_ = new QComboBox(page);
    branch_->setObjectName(QStringLiteral("LauncherBranch"));
    branch_->setEditable(true);
    branch_->setInsertPolicy(QComboBox::NoInsert);
    branch_->setCurrentText(QSettings().value(branchKey, QStringLiteral("experimental")).toString());
    branchRow->addWidget(branch_, 1);
    buildButton_ = new QPushButton(tr("Build and start"), page);
    buildButton_->setObjectName(QStringLiteral("PrimaryButton"));
    buildButton_->setIcon(Icons::get(Icon::LocalBuild));
    connect(buildButton_, &QPushButton::clicked, this, &LauncherWindow::startLocalBuild);
    branchRow->addWidget(buildButton_);
    column->addLayout(branchRow);

    log_ = new QPlainTextEdit(page);
    log_->setObjectName(QStringLiteral("LauncherLog"));
    log_->setReadOnly(true);
    log_->setMaximumBlockCount(5000);
    log_->setPlaceholderText(tr("The build’s output appears here."));
    column->addWidget(log_, 1);

    connect(localBuild_, &LocalBuild::output, this, [this](const QString& text) { log_->appendPlainText(text); });
    connect(localBuild_, &LocalBuild::finished, this, [this](bool ok) {
        buildButton_->setText(tr("Build and start"));
        buildButton_->setObjectName(QStringLiteral("PrimaryButton"));
        repolish(buildButton_);
        log_->appendPlainText(ok ? tr("\nDone.") : tr("\nThe build stopped with an error (see above)."));
        setStatus(ok ? tr("Built %1.").arg(branch_->currentText()) : tr("The local build failed."));
    });
    return page;
}

void LauncherWindow::applyDeveloperMode() {
    const bool on = QSettings().value(developerKey, false).toBool();
    versionsTab_->parentWidget()->setVisible(on);
    if (!on && pages_->currentIndex() != 0) {
        pages_->setCurrentIndex(0);
        versionsTab_->setChecked(true);
    }
}

void LauncherWindow::showLocalBuild(const QString& branch) {
    QSettings().setValue(developerKey, true);
    applyDeveloperMode();
    if (!branch.isEmpty()) branch_->setCurrentText(branch);
    buildTab_->setChecked(true);
    pages_->setCurrentIndex(1);
}

void LauncherWindow::startLocalBuild() {
    if (localBuild_->running()) {
        localBuild_->stop();
        return;
    }
    QSettings().setValue(repositoryKey, repository_->text());
    QSettings().setValue(branchKey, branch_->currentText());
    log_->clear();
    QString error;
    if (!localBuild_->start(QDir::fromNativeSeparators(repository_->text().trimmed()), branch_->currentText(), &error)) {
        log_->appendPlainText(error);
        setStatus(error);
        return;
    }
    buildButton_->setText(tr("Stop"));
    buildButton_->setObjectName(QString());
    repolish(buildButton_);
    setStatus(tr("Building %1…").arg(branch_->currentText().isEmpty() ? tr("the current branch") : branch_->currentText()));
}

// --- The list -------------------------------------------------------------------------------------------------------

std::optional<Entry> LauncherWindow::entry(const QString& key) const {
    for (const Entry& e : entries_)
        if (e.key() == key) return e;
    return std::nullopt;
}

void LauncherWindow::select(const QString& key) {
    selected_ = key;
    QSettings().setValue(chosenLineKey, key);
    for (auto it = rows_.cbegin(); it != rows_.cend(); ++it) {
        if (!it.value()) continue;
        it.value()->setProperty("selected", it.key() == key);
        repolish(it.value());
    }
    showNotes();
}

void LauncherWindow::rebuildList() {
    rows_.clear();
    while (QLayoutItem* item = listLayout_->takeAt(0)) {
        if (QWidget* w = item->widget()) discard(w);
        delete item;
    }
    if (!entry(selected_)) {
        selected_ = lineId(Line::Experimental);
        for (const Entry& e : entries_)
            if (!e.installed.isEmpty()) {
                selected_ = e.key();
                break;
            }
    }
    std::optional<Line> section;
    for (const Entry& e : entries_) {
        if (!section || *section != e.line) {
            section = e.line;
            const QString name = e.line == Line::Stable ? tr("STABLE") : e.line == Line::Experimental ? tr("EXPERIMENTAL") : tr("PULL REQUESTS");
            QLabel* heading = label(name, "LauncherSection", this);
            if (listLayout_->count() > 0) listLayout_->addSpacing(token("launcher.sectionGap") - token("launcher.spacing"));
            listLayout_->addWidget(heading);
        }
        QFrame* row = makeRow(e);
        rows_.insert(e.key(), row);
        listLayout_->addWidget(row);
        updateRow(e.key());
    }
    const bool anyPullRequest = std::any_of(entries_.cbegin(), entries_.cend(), [](const Entry& e) { return e.line == Line::PullRequest; });
    if (!anyPullRequest) {
        listLayout_->addSpacing(token("launcher.sectionGap") - token("launcher.spacing"));
        listLayout_->addWidget(label(tr("PULL REQUESTS"), "LauncherSection", this));
        QLabel* none = label(catalogKnown_ ? tr("No open pull request has a build.") : tr("Not checked yet."), "LauncherHint", this);
        listLayout_->addWidget(none);
    }
    listLayout_->addStretch(1);
    // Branches for a local build: the channels' and every pull request's.
    if (branch_) {
        const QString current = branch_->currentText();
        QStringList branches{QStringLiteral("experimental"), QStringLiteral("main")};
        for (const Entry& e : entries_)
            if (e.available && !e.available->branch.isEmpty() && !branches.contains(e.available->branch)) branches.append(e.available->branch);
        branch_->clear();
        branch_->addItems(branches);
        branch_->setCurrentText(current);
    }
    select(selected_);
    emit listChanged();
}

QFrame* LauncherWindow::makeRow(const Entry& e) {
    auto* row = new QFrame(this);
    row->setObjectName(QStringLiteral("LauncherRow"));
    row->setProperty("key", e.key());
    row->installEventFilter(this);
    row->setCursor(Qt::PointingHandCursor);
    auto* layout = new QHBoxLayout(row);
    layout->setContentsMargins(token("launcher.rowPaddingX"), token("launcher.rowPaddingY"), token("launcher.rowPaddingX") - 4,
                               token("launcher.rowPaddingY"));
    layout->setSpacing(12);

    auto* icon = new QLabel(row);
    const int size = token("launcher.rowIcon");
    icon->setPixmap((e.line == Line::PullRequest ? Icons::get(Icon::PullRequest) : Brand::appIcon()).pixmap(size, size));
    icon->setFixedSize(size, size);
    icon->setAttribute(Qt::WA_TransparentForMouseEvents);
    layout->addWidget(icon);

    auto* text = new QVBoxLayout;
    text->setSpacing(2);
    auto* titleRow = new QHBoxLayout;
    titleRow->setSpacing(8);
    auto* title = new ElidedLabel(e.heading(), row);
    title->setObjectName(QStringLiteral("LauncherRowTitle"));
    title->setToolTip(e.heading());
    title->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    titleRow->addWidget(title, 1);
    QLabel* badge = label(QString(), "LauncherRowBadge", row);
    badge->setAttribute(Qt::WA_TransparentForMouseEvents);
    titleRow->addWidget(badge);
    text->addLayout(titleRow);
    auto* detail = new ElidedLabel(row);
    detail->setObjectName(QStringLiteral("LauncherRowDetail"));
    detail->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    detail->setAttribute(Qt::WA_TransparentForMouseEvents);
    text->addWidget(detail);
    auto* bar = new QProgressBar(row);
    bar->setObjectName(QStringLiteral("LauncherProgress"));
    bar->setTextVisible(false);
    bar->setRange(0, 1000);
    bar->hide();
    text->addWidget(bar);
    layout->addLayout(text, 1);

    const QString key = e.key();
    auto* secondary = new QPushButton(row);
    secondary->setProperty("role", QStringLiteral("secondary"));
    connect(secondary, &QPushButton::clicked, this, [this, key] {
        // Start beside Update: the version already here.
        if (const auto e = entry(key); e && !e->installed.isEmpty()) {
            if (!library_->launch(e->installed.first().id)) setStatus(tr("%1 couldn’t be started.").arg(e->heading()));
            else setStatus(tr("Started %1 %2.").arg(e->heading(), e->installed.first().shownVersion));
        }
    });
    layout->addWidget(secondary);
    auto* primary = new QPushButton(row);
    primary->setProperty("role", QStringLiteral("primary"));
    primary->setMinimumWidth(96);
    connect(primary, &QPushButton::clicked, this, [this, key] { activate(key); });
    layout->addWidget(primary);

    auto* more = new QToolButton(row);
    more->setObjectName(QStringLiteral("LauncherRowMenu"));
    more->setText(QStringLiteral("⋯"));
    more->setToolTip(tr("More"));
    more->setPopupMode(QToolButton::InstantPopup);
    auto* menu = new QMenu(more);
    connect(menu, &QMenu::aboutToShow, this, [this, menu, key] {
        menu->clear();
        const auto e = entry(key);
        if (!e) return;
        for (int i = 1; i < e->installed.size(); ++i) {
            const Build b = e->installed[i];
            menu->addAction(Icons::get(Icon::Launch), tr("Start %1").arg(b.shownVersion), this, [this, b] {
                if (!library_->launch(b.id)) setStatus(tr("%1 couldn’t be started.").arg(b.shownVersion));
            });
        }
        if (e->installed.size() > 1) menu->addSeparator();
        for (const Build& b : e->installed) {
            const QString id = b.id;
            menu->addAction(Icons::get(Icon::Delete), tr("Remove %1").arg(b.shownVersion), this, [this, id] { removeVersion(id); });
        }
        if (!e->installed.isEmpty()) {
            const QString path = library_->pathOf(e->installed.first().id);
            menu->addAction(Icons::get(Icon::FolderOpen), tr("Show in folder"), this,
                            [path] { QDesktopServices::openUrl(QUrl::fromLocalFile(path)); });
        }
        const Build* b = e->available ? &*e->available : e->installed.isEmpty() ? nullptr : &e->installed.first();
        if (b && b->page.isValid()) {
            menu->addSeparator();
            const QUrl page = b->page;
            menu->addAction(Icons::get(Icon::OpenWeb), tr("Show on GitHub"), this, [page] { QDesktopServices::openUrl(page); });
        }
        if (b && !b->branch.isEmpty() && QSettings().value(developerKey, false).toBool()) {
            const QString branch = b->branch;
            menu->addAction(Icons::get(Icon::LocalBuild), tr("Build this branch locally"), this, [this, branch] { showLocalBuild(branch); });
        }
    });
    more->setMenu(menu);
    layout->addWidget(more);
    return row;
}

void LauncherWindow::updateRow(const QString& key) {
    QFrame* row = rows_.value(key);
    const auto e = entry(key);
    if (!row || !e) return;
    auto* detail = row->findChild<QLabel*>(QStringLiteral("LauncherRowDetail"));
    auto* badge = row->findChild<QLabel*>(QStringLiteral("LauncherRowBadge"));
    auto* bar = row->findChild<QProgressBar*>(QStringLiteral("LauncherProgress"));
    QPushButton* primary = nullptr;
    QPushButton* secondary = nullptr;
    for (QPushButton* b : row->findChildren<QPushButton*>())
        (b->property("role").toString() == QLatin1String("primary") ? primary : secondary) = b;

    // A download of this line in progress.
    QString busyId;
    for (auto it = installing_.cbegin(); it != installing_.cend(); ++it)
        if (it.value() == key) busyId = it.key();

    QStringList parts;
    QString badgeText;
    const Build* installedNewest = e->installed.isEmpty() ? nullptr : &e->installed.first();
    if (!busyId.isEmpty()) {
        const auto [received, total] = progress_.value(busyId, {0, 0});
        bar->show();
        if (received < 0) {
            bar->setRange(0, 0);
            parts << tr("Unpacking…");
        } else {
            bar->setRange(0, 1000);
            bar->setValue(total > 0 ? int(received * 1000 / total) : 0);
            parts << (total > 0 ? tr("Downloading %1 % · %2 of %3").arg(received * 100 / total).arg(megabytes(received), megabytes(total))
                                : tr("Downloading…"));
        }
        primary->setText(tr("Cancel"));
        primary->setIcon({});
        primary->setObjectName(QString());
        primary->setEnabled(true);
        secondary->hide();
    } else {
        bar->hide();
        if (e->updateAvailable()) {
            parts << tr("%1 installed").arg(installedNewest->shownVersion) << tr("%1 is available").arg(e->available->shownVersion);
            badgeText = tr("UPDATE");
            primary->setText(tr("Update"));
            primary->setIcon(Icons::get(Icon::Download));
            secondary->setText(tr("Start"));
            secondary->show();
        } else if (installedNewest) {
            parts << installedNewest->shownVersion;
            if (e->line == Line::PullRequest && catalogKnown_ && !e->available) parts << tr("pull request closed");
            else if (installedNewest->published.isValid()) parts << dateText(installedNewest->published);
            if (e->installed.size() > 1) parts << tr("%n more installed", nullptr, int(e->installed.size()) - 1);
            badgeText = tr("INSTALLED");
            primary->setText(tr("Start"));
            primary->setIcon(Icons::get(Icon::Launch));
            secondary->hide();
        } else if (e->available) {
            parts << e->available->shownVersion << dateText(e->available->published);
            if (e->available->size > 0) parts << megabytes(e->available->size);
            primary->setText(tr("Download"));
            primary->setIcon(Icons::get(Icon::Download));
            secondary->hide();
        } else {
            parts << (catalogKnown_ ? (e->line == Line::Stable ? tr("No stable release yet.") : tr("No build to download yet."))
                                    : tr("Not checked yet."));
            primary->setText(tr("Download"));
            primary->setIcon(Icons::get(Icon::Download));
            secondary->hide();
        }
        primary->setObjectName(QStringLiteral("PrimaryButton"));
        primary->setEnabled(installedNewest || e->available);
    }
    parts.removeAll(QString());
    detail->setText(parts.join(QStringLiteral("  ·  ")));
    badge->setText(badgeText);
    badge->setVisible(!badgeText.isEmpty());
    repolish(primary);
}

bool LauncherWindow::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::MouseButtonPress) {
        const QString key = watched->property("key").toString();
        if (!key.isEmpty()) select(key);
    } else if (event->type() == QEvent::MouseButtonDblClick) {
        const QString key = watched->property("key").toString();
        if (const auto e = entry(key); e && !e->installed.isEmpty()) library_->launch(e->installed.first().id);
    }
    return QWidget::eventFilter(watched, event);
}

void LauncherWindow::showNotes() {
    while (QLayoutItem* item = notesLayout_->takeAt(0)) {
        if (QWidget* w = item->widget()) discard(w);
        delete item;
    }
    const auto e = entry(selected_);
    if (!e) return;
    const Build* b = e->available ? &*e->available : e->installed.isEmpty() ? nullptr : &e->installed.first();
    QLabel* title = label(e->heading(), "LauncherNotesTitle", notes_);
    title->setWordWrap(true);
    title->setTextFormat(Qt::PlainText);
    notesLayout_->addWidget(title);
    if (!b) {
        QLabel* none = label(e->line == Line::Stable ? tr("Stable versions are made from tagged releases of main. None is out yet.")
                                                     : tr("Nothing to download yet."),
                             "LauncherHint", notes_);
        none->setWordWrap(true);
        notesLayout_->addWidget(none);
        notesLayout_->addStretch(1);
        return;
    }
    QStringList meta{b->shownVersion};
    if (b->published.isValid()) meta << dateText(b->published);
    if (!b->branch.isEmpty() && e->line == Line::PullRequest) meta << b->branch;
    QLabel* metaLabel = label(meta.join(QStringLiteral("  ·  ")), "LauncherNotesMeta", notes_);
    metaLabel->setWordWrap(true);
    notesLayout_->addWidget(metaLabel);
    notesLayout_->addSpacing(6);

    // "New: …", "Improved: …" and "Fixed: …" lines (packaging/release_notes.py) under their headings; others as they are.
    const QStringList kinds{QStringLiteral("New"), QStringLiteral("Improved"), QStringLiteral("Fixed")};
    QMap<int, QStringList> grouped;
    for (const QString& line : b->notes) {
        int kind = 3;
        QString text = line;
        for (int k = 0; k < kinds.size(); ++k)
            if (line.startsWith(kinds[k] + QLatin1Char(':'))) {
                kind = k;
                text = line.mid(kinds[k].size() + 1).trimmed();
            }
        grouped[kind].append(text);
    }
    if (grouped.isEmpty()) notesLayout_->addWidget(label(tr("No release notes."), "LauncherHint", notes_));
    for (auto it = grouped.cbegin(); it != grouped.cend(); ++it) {
        if (it.key() < 3) notesLayout_->addWidget(label(tr(qPrintable(kinds[it.key()])), "LauncherNotesGroup", notes_));
        else if (grouped.size() > 1) notesLayout_->addWidget(label(tr("Other"), "LauncherNotesGroup", notes_));
        for (const QString& text : it.value()) {
            QLabel* item = new QLabel(QStringLiteral("•  ") + text, notes_);
            item->setWordWrap(true);
            item->setTextFormat(Qt::PlainText);
            notesLayout_->addWidget(item);
        }
        notesLayout_->addSpacing(4);
    }
    notesLayout_->addSpacing(8);
    if (b->page.isValid()) {
        auto* github = new QPushButton(Icons::get(Icon::OpenWeb), tr("Show on GitHub"), notes_);
        const QUrl page = e->line == Line::PullRequest && !Brand::current().repository.isEmpty()
                              ? QUrl(QStringLiteral("https://github.com/%1/pull/%2").arg(Brand::current().repository).arg(e->pullRequest))
                              : b->page;
        connect(github, &QPushButton::clicked, this, [page] { QDesktopServices::openUrl(page); });
        auto* buttons = new QHBoxLayout;
        buttons->addWidget(github);
        buttons->addStretch(1);
        notesLayout_->addLayout(buttons);
    }
    notesLayout_->addStretch(1);
}

// --- Actions --------------------------------------------------------------------------------------------------------

void LauncherWindow::activate(const QString& key) {
    const auto e = entry(key);
    if (!e) return;
    for (auto it = installing_.cbegin(); it != installing_.cend(); ++it)
        if (it.value() == key) return installer_->cancel(it.key());
    if (e->updateAvailable() || (e->installed.isEmpty() && e->available)) return installBuild(*e->available);
    if (!e->installed.isEmpty()) {
        const Build& b = e->installed.first();
        if (library_->launch(b.id)) setStatus(tr("Started %1 %2.").arg(e->heading(), b.shownVersion));
        else setStatus(tr("%1 couldn’t be started: %2 is missing.").arg(e->heading(), QDir::toNativeSeparators(library_->executableOf(b.id))));
    }
}

void LauncherWindow::installBuild(const Build& build) {
    const auto e = std::find_if(entries_.cbegin(), entries_.cend(), [&](const Entry& x) {
        return x.line == build.line && (x.line != Line::PullRequest || x.pullRequest == build.pullRequest);
    });
    if (e == entries_.cend()) return;
    installing_.insert(build.id, e->key());
    progress_.insert(build.id, {0, build.size});
    updateRow(e->key());
    setStatus(tr("Downloading %1 %2…").arg(build.heading(), build.shownVersion));
    installer_->install(build);
}

void LauncherWindow::installFinished(const QString& id, bool ok, const QString& message) {
    const QString key = installing_.take(id);
    progress_.remove(id);
    QString text = message;
    if (ok && !QSettings().value(keepOlderKey, false).toBool()) {
        // The update replaces the versions of this line that were here before.
        if (const auto e = entry(key))
            for (const Build& old : e->installed)
                if (old.id != id && !library_->remove(old.id)) text += QLatin1Char(' ') + tr("%1 is still running, so it was kept.").arg(old.shownVersion);
    }
    entries_ = entries(catalog_, library_->installed(), catalogKnown_);
    rebuildList();
    setStatus(text);
}

bool LauncherWindow::removeVersion(const QString& id) {
    QString error;
    const bool ok = library_->remove(id, &error);
    entries_ = entries(catalog_, library_->installed(), catalogKnown_);
    rebuildList();
    setStatus(ok ? tr("Removed.") : error);
    return ok;
}

void LauncherWindow::setStatus(const QString& text) { status_->setText(text); }

// --- GitHub ---------------------------------------------------------------------------------------------------------

void LauncherWindow::fetch(const QString& url, const QString& cacheName, std::function<void(QByteArray, bool)> done) {
    QNetworkRequest request{QUrl(url)};
    request.setRawHeader("Accept", "application/vnd.github+json");
    request.setRawHeader("X-GitHub-Api-Version", "2022-11-28");
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("PhotoEditorLauncher/" PE_VERSION));
    const QString cachePath = QDir(cacheFolder()).filePath(cacheName);
    const QString etagKey = QStringLiteral("cache/etag/") + cacheName;
    // An unchanged list costs nothing against GitHub's hourly limit for unsigned requests.
    const QString etag = QSettings().value(etagKey).toString();
    if (!etag.isEmpty() && QFile::exists(cachePath)) request.setRawHeader("If-None-Match", etag.toUtf8());
    QNetworkReply* reply = network_->get(request);
    connect(reply, &QNetworkReply::finished, this, [reply, cachePath, etagKey, done] {
        reply->deleteLater();
        const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        QFile cache(cachePath);
        if (code == 200) {
            const QByteArray body = reply->readAll();
            QDir().mkpath(QFileInfo(cachePath).path());
            if (cache.open(QIODevice::WriteOnly)) cache.write(body);
            QSettings().setValue(etagKey, QString::fromUtf8(reply->rawHeader("ETag")));
            return done(body, true);
        }
        if (code == 404) return done(QByteArray(), true); // No such release (no stable one yet).
        const QByteArray cached = cache.open(QIODevice::ReadOnly) ? cache.readAll() : QByteArray();
        done(cached, code == 304);
    });
}

void LauncherWindow::refresh() {
    if (!options_.useNetwork || pendingFetches_ > 0) return;
    if (Brand::current().repository.isEmpty()) return setStatus(tr("No repository is set up for this launcher."));
    pendingFetches_ = 2;
    fetchFailed_ = false;
    refreshButton_->setEnabled(false);
    setStatus(tr("Checking GitHub…"));
    auto finish = [this] {
        if (--pendingFetches_ > 0) return;
        refreshButton_->setEnabled(true);
        setReleases(fetchedReleases_, fetchedLatest_);
        setStatus(fetchFailed_ ? tr("GitHub couldn’t be reached; showing what was listed last time.")
                               : tr("Checked GitHub %1.").arg(QLocale().toString(QTime::currentTime(), QStringLiteral("HH:mm"))));
    };
    fetch(releasesUrl() + QStringLiteral("?per_page=100"), QStringLiteral("releases.json"), [this, finish](QByteArray body, bool ok) {
        fetchedReleases_ = body;
        fetchFailed_ |= !ok;
        finish();
    });
    // The newest stable release, should a hundred newer pre-releases push it off the first page.
    fetch(releasesUrl() + QStringLiteral("/latest"), QStringLiteral("latest.json"), [this, finish](QByteArray body, bool ok) {
        fetchedLatest_ = body;
        fetchFailed_ |= !ok;
        finish();
    });
}

void LauncherWindow::setReleases(const QByteArray& releases, const QByteArray& latest) {
    QList<Build> builds = Catalog::parse(releases);
    for (const Build& b : Catalog::parse(latest))
        if (std::none_of(builds.cbegin(), builds.cend(), [&](const Build& x) { return x.id == b.id; })) builds.append(b);
    const bool known = !releases.isEmpty() || !latest.isEmpty();
    if (!known && catalogKnown_) return; // Keep what is listed rather than show nothing.
    catalog_ = builds;
    catalogKnown_ = known;
    entries_ = entries(catalog_, library_->installed(), catalogKnown_);
    rebuildList();
}

// --- Settings -------------------------------------------------------------------------------------------------------

void LauncherWindow::openSettings() {
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Launcher Settings"));
    auto* column = new QVBoxLayout(&dialog);
    const int padding = token("settings.padding");
    column->setContentsMargins(padding, padding, padding, padding);
    column->setSpacing(10);

    column->addWidget(label(tr("Installed versions are kept in"), "FieldTitle", &dialog));
    auto* folderRow = new QHBoxLayout;
    auto* folder = new QLineEdit(QDir::toNativeSeparators(library_->folder()), &dialog);
    folder->setReadOnly(true);
    folder->setMinimumWidth(360);
    folderRow->addWidget(folder, 1);
    auto* change = new QPushButton(tr("Change…"), &dialog);
    connect(change, &QPushButton::clicked, &dialog, [&] {
        const QString chosen = QFileDialog::getExistingDirectory(&dialog, tr("Where versions are installed"), library_->folder());
        if (!chosen.isEmpty()) folder->setText(QDir::toNativeSeparators(chosen));
    });
    folderRow->addWidget(change);
    column->addLayout(folderRow);
    auto* folderHint = label(tr("Versions already installed stay where they are; move them yourself if you change this."), "LauncherHint", &dialog);
    folderHint->setWordWrap(true);
    column->addWidget(folderHint);
    column->addSpacing(6);

    auto* keepOlder = new QCheckBox(tr("Keep the previous version when updating"), &dialog);
    keepOlder->setChecked(QSettings().value(keepOlderKey, false).toBool());
    column->addWidget(keepOlder);
    auto* developer = new QCheckBox(tr("Developer mode: build branches on this computer"), &dialog);
    developer->setChecked(QSettings().value(developerKey, false).toBool());
    column->addWidget(developer);
    column->addStretch(1);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Ok)->setObjectName(QStringLiteral("PrimaryButton"));
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    column->addWidget(buttons);
    if (dialog.exec() != QDialog::Accepted) return;

    QSettings().setValue(keepOlderKey, keepOlder->isChecked());
    QSettings().setValue(developerKey, developer->isChecked());
    const QString chosen = QDir::fromNativeSeparators(folder->text());
    if (QDir(chosen) != QDir(library_->folder()) && options_.libraryFolder.isEmpty() && !installer_->busy()) {
        QSettings().setValue(folderKey, chosen);
        QDir().mkpath(chosen);
        library_ = std::make_unique<Library>(chosen);
        delete installer_;
        makeInstaller();
        entries_ = entries(catalog_, library_->installed(), catalogKnown_);
        rebuildList();
    }
    applyDeveloperMode();
}

} // namespace pe::launcher
