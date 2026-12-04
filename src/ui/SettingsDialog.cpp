#include "ui/SettingsDialog.h"

#include "app/Brand.h"
#include "app/Updater.h"
#include "automation/AutomationProtocol.h"
#include "document/Autosave.h"
#include "document/Navigation.h"
#include "icons/IconProvider.h"
#include "theme/Theme.h"
#include "ui/Controls.h"
#include "ui/McpConnect.h"
#include "ui/Shortcuts.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QPushButton>
#include <QButtonGroup>
#include <QRadioButton>
#include <QScrollArea>
#include <QSettings>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

namespace pe {

namespace {

int token(const char* key) { return Theme::size(QStringLiteral("size.") + QString::fromLatin1(key)); }

QLabel* heading(const QString& text, QWidget* parent) {
    auto* label = new QLabel(text, parent);
    QFont font = label->font();
    font.setPointSizeF(font.pointSizeF() * 1.45);
    font.setWeight(QFont::DemiBold);
    label->setFont(font);
    return label;
}

QLabel* title(const QString& text, QWidget* parent) {
    auto* label = new QLabel(text, parent);
    QFont font = label->font();
    font.setWeight(QFont::DemiBold);
    label->setFont(font);
    return label;
}

QLabel* note(const QString& text, QWidget* parent) {
    auto* label = new QLabel(text, parent);
    label->setObjectName(QStringLiteral("Secondary"));
    label->setWordWrap(true);
    QFont font = label->font();
    font.setPointSizeF(font.pointSizeF() * 0.85);
    label->setFont(font);
    return label;
}

// A rounded card with a faint ink wash, its rows stacked.
QVBoxLayout* card(QVBoxLayout* page, QWidget* parent) {
    auto* frame = new QFrame(parent);
    frame->setObjectName(QStringLiteral("SettingsCard"));
    QColor wash = Theme::color(QStringLiteral("color.ink"));
    wash.setAlphaF(0.04f);
    frame->setStyleSheet(QStringLiteral("QFrame#SettingsCard { background: %1; border-radius: %2px; }")
                             .arg(wash.name(QColor::HexArgb))
                             .arg(token("settings.cardRadius")));
    auto* rows = new QVBoxLayout(frame);
    const int padding = token("settings.cardPadding");
    rows->setContentsMargins(padding, padding, padding, padding);
    rows->setSpacing(12);
    page->addWidget(frame);
    return rows;
}

QFrame* divider(QWidget* parent) {
    auto* line = new QFrame(parent);
    line->setObjectName(QStringLiteral("Divider"));
    line->setFixedHeight(1);
    return line;
}

QWidget* scrolling(QWidget* content, QWidget* parent) {
    auto* area = new QScrollArea(parent);
    area->setWidgetResizable(true);
    area->setFrameShape(QFrame::NoFrame);
    area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff); // Rows wrap to the width instead.
    area->setWidget(content);
    return area;
}

} // namespace

SettingsDialog::SettingsDialog(Shortcuts* shortcuts, Updater* updater, QWidget* parent) : QDialog(parent) {
    setObjectName(QStringLiteral("SettingsDialog"));
    setWindowTitle(tr("Settings"));
    setFixedSize(token("settings.width"), token("settings.height"));
    auto* column = new QVBoxLayout(this);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);

    auto* strip = new QHBoxLayout;
    strip->setContentsMargins(0, 6, 0, 6);
    strip->setSpacing(4);
    strip->addStretch(1);
    const QList<std::pair<QString, Icon>> names = {{tr("General"), Icon::SettingsGeneral},
                                                   {tr("Shortcuts"), Icon::SettingsShortcuts},
                                                   {tr("Updates"), Icon::SettingsUpdates}};
    for (int i = 0; i < names.size(); ++i) {
        auto* tab = new QToolButton(this);
        tab->setObjectName(QStringLiteral("SettingsTab"));
        tab->setText(names[i].first);
        tab->setAccessibleName(names[i].first);
        tab->setIcon(Icons::get(names[i].second));
        tab->setIconSize(QSize(token("settings.tabIcon"), token("settings.tabIcon")));
        tab->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        tab->setCheckable(true);
        tab->setAutoRaise(true);
        tab->setFixedSize(token("settings.tabWidth"), token("settings.tabHeight"));
        connect(tab, &QToolButton::clicked, this, [this, i] { showPage(i); });
        strip->addWidget(tab);
        tabs_.append(tab);
    }
    strip->addStretch(1);
    column->addLayout(strip);
    column->addWidget(divider(this));

    pages_ = new QStackedWidget(this);
    pages_->addWidget(scrolling(buildGeneral(), this));
    auto* list = new ShortcutsDialog(shortcuts, pages_);
    list->setWindowFlags(Qt::Widget);
    pages_->addWidget(list);
    pages_->addWidget(scrolling(buildUpdates(updater), this));
    column->addWidget(pages_, 1);
    showPage(QSettings().value(QStringLiteral("settings/page"), 0).toInt());
}

void SettingsDialog::showPage(int index) {
    index = std::clamp(index, 0, int(tabs_.size()) - 1);
    pages_->setCurrentIndex(index);
    for (int i = 0; i < tabs_.size(); ++i) tabs_[i]->setChecked(i == index);
    QSettings().setValue(QStringLiteral("settings/page"), index);
    if (index == 0) refreshConnections();
}

int SettingsDialog::page() const { return pages_->currentIndex(); }

void SettingsDialog::refreshConnections() {
    for (const auto& sync : syncs_) sync();
}

// Back from an AI app: see what changed there.
void SettingsDialog::changeEvent(QEvent* event) {
    if (event->type() == QEvent::ActivationChange && isActiveWindow()) refreshConnections();
    QDialog::changeEvent(event);
}

QWidget* SettingsDialog::buildGeneral() {
    auto* content = new QWidget(this);
    auto* page = new QVBoxLayout(content);
    const int padding = token("settings.padding");
    page->setContentsMargins(padding, padding, padding, padding);
    page->setSpacing(token("settings.spacing"));
    page->addWidget(heading(tr("General"), content));

    QVBoxLayout* look = card(page, content);
    auto* appearanceRow = new QHBoxLayout;
    appearanceRow->addWidget(title(tr("Appearance"), content));
    appearanceRow->addStretch(1);
    auto* appearance = new SegmentedControl({tr("Dark"), tr("Light")}, content);
    appearance->setObjectName(QStringLiteral("SettingsAppearance"));
    appearance->setCurrent(Theme::instance().mode() == ThemeMode::Dark ? 0 : 1);
    connect(appearance, &SegmentedControl::picked, this, [](int index) {
        const ThemeMode mode = index == 0 ? ThemeMode::Dark : ThemeMode::Light;
        Theme::instance().apply(*qApp, mode);
        QSettings().setValue(QStringLiteral("appearance"), mode == ThemeMode::Dark ? QStringLiteral("Dark") : QStringLiteral("Light"));
    });
    syncs_.append([appearance] { appearance->setCurrent(Theme::instance().mode() == ThemeMode::Dark ? 0 : 1); });
    appearanceRow->addWidget(appearance);
    look->addLayout(appearanceRow);

    // How the mouse and keys move around the canvas: the original's controls, or Blender's.
    QVBoxLayout* navigation = card(page, content);
    auto* navigationRow = new QHBoxLayout;
    auto* navigationText = new QVBoxLayout;
    navigationText->setSpacing(3);
    navigationText->addWidget(title(tr("Canvas Navigation"), content));
    QLabel* navigationNote = note({}, content);
    navigationNote->setObjectName(QStringLiteral("SettingsNavigationNote"));
    navigationText->addWidget(navigationNote);
    navigationRow->addLayout(navigationText, 1);
    auto* preset = new SegmentedControl({tr("Standard"), tr("Blender")}, content);
    preset->setObjectName(QStringLiteral("SettingsNavigation"));
    preset->setAccessibleName(tr("Canvas Navigation"));
    navigationRow->addWidget(preset, 0, Qt::AlignTop);
    navigation->addLayout(navigationRow);
    const auto describe = [navigationNote](NavigationPreset value) {
        navigationNote->setText(
            value == NavigationPreset::Blender
                ? tr("Wheel zooms at the pointer; Ctrl+wheel and Shift+wheel scroll. Middle-drag pans, Ctrl+middle-drag zooms. "
                     "F or Home frames the canvas, numpad . the selection; numpad + and − zoom, numpad 1, 2, 4, 8 pick a zoom "
                     "(with Ctrl 1:2, 1:4, 1:8).")
                : tr("Wheel scrolls; Ctrl+wheel zooms at the pointer. Middle-drag, Space-drag or the Hand tool pans. F frames the canvas."));
    };
    const auto syncNavigation = [preset, describe] {
        preset->setCurrent(Navigation::preset() == NavigationPreset::Blender ? 1 : 0);
        describe(Navigation::preset());
    };
    syncNavigation();
    syncs_.append(syncNavigation);
    connect(preset, &SegmentedControl::picked, this, [describe](int index) {
        const NavigationPreset value = index == 1 ? NavigationPreset::Blender : NavigationPreset::Standard;
        Navigation::setPreset(value);
        describe(value);
    });

    // Autosave backups into the project's .comp1 beside it (Autosave.h); Save alone writes the .comp.
    QVBoxLayout* autosave = card(page, content);
    auto* autosaveRow = new QHBoxLayout;
    auto* autosaveText = new QVBoxLayout;
    autosaveText->setSpacing(3);
    autosaveText->addWidget(title(tr("Autosave"), content));
    autosaveText->addWidget(note(tr("Keeps backups of unsaved work in one file beside the project (Photo.comp1). Save always "
                                    "writes the project itself; open a backup from File › Open Autosave."),
                                 content));
    autosaveRow->addLayout(autosaveText, 1);
    auto* autosaveOn = new QCheckBox(content);
    autosaveOn->setObjectName(QStringLiteral("SettingsAutosave"));
    autosaveOn->setAccessibleName(tr("Autosave"));
    autosaveRow->addWidget(autosaveOn, 0, Qt::AlignTop);
    autosave->addLayout(autosaveRow);
    autosave->addWidget(divider(content));
    const auto numberRow = [&](const QString& label, const QString& objectName, int minimum, int maximum, const QString& suffix) {
        auto* row = new QHBoxLayout;
        row->addWidget(new QLabel(label, content));
        row->addStretch(1);
        auto* box = new QSpinBox(content);
        box->setObjectName(objectName);
        box->setAccessibleName(label);
        box->setRange(minimum, maximum);
        box->setSuffix(suffix);
        box->setFixedWidth(token("settings.numberWidth"));
        row->addWidget(box);
        autosave->addLayout(row);
        return box;
    };
    QSpinBox* minutes = numberRow(tr("Save a backup every"), QStringLiteral("SettingsAutosaveMinutes"), 1, 24 * 60, tr(" min"));
    QSpinBox* keep = numberRow(tr("Backups to keep"), QStringLiteral("SettingsAutosaveKeep"), 1, Autosave::maxKeep, QString());
    const auto syncAutosave = [autosaveOn, minutes, keep] {
        const QSignalBlocker a(autosaveOn), b(minutes), c(keep);
        autosaveOn->setChecked(Autosave::enabled());
        minutes->setValue(Autosave::intervalMinutes());
        keep->setValue(Autosave::keepCount());
        minutes->setEnabled(Autosave::enabled());
        keep->setEnabled(Autosave::enabled());
    };
    syncAutosave();
    syncs_.append(syncAutosave);
    connect(autosaveOn, &QCheckBox::toggled, this, [syncAutosave](bool on) {
        Autosave::setEnabled(on);
        syncAutosave();
    });
    connect(minutes, &QSpinBox::valueChanged, this, [](int value) { Autosave::setIntervalMinutes(value); });
    connect(keep, &QSpinBox::valueChanged, this, [](int value) { Autosave::setKeepCount(value); });

    const QString name = Brand::current().displayName;
    QVBoxLayout* mcp = card(page, content);
    auto* allowRow = new QHBoxLayout;
    auto* allowText = new QVBoxLayout;
    allowText->setSpacing(3);
    allowText->addWidget(title(tr("Allow MCP control"), content));
    allowText->addWidget(note(tr("Lets AI apps view and edit your open projects."), content));
    allowRow->addLayout(allowText, 1);
    allow_ = new QCheckBox(content);
    allow_->setObjectName(QStringLiteral("SettingsAllowMcp"));
    allow_->setAccessibleName(tr("Allow MCP control"));
    allowRow->addWidget(allow_, 0, Qt::AlignVCenter);
    mcp->addLayout(allowRow);
    mcp->addWidget(divider(content));
    mcp->addWidget(note(tr("Add %1 to your AI app").arg(name), content));

    problem_ = note({}, content);
    problem_->setObjectName(QStringLiteral("SettingsMcpProblem"));
    problem_->setStyleSheet(QStringLiteral("color: %1;").arg(Theme::color(QStringLiteral("color.danger")).name()));
    problem_->hide();
    const auto report = [this](const QString& message) {
        problem_->setText(message);
        problem_->setVisible(!message.isEmpty());
        refreshConnections();
    };

    // One AI app: its name (a green dot once connected), a note on where it stands, and its button.
    struct Client {
        QString name;
        std::function<bool()> installed, connected;
        std::function<QString()> connect, disconnect;
        QString missing, offNote, readyNote, connectedNote;
    };
    const QList<Client> clients = {
        {tr("ChatGPT"), McpConnect::chatGptInstalled, McpConnect::chatGptConnected, McpConnect::connectChatGpt,
         McpConnect::disconnectChatGpt, tr("ChatGPT isn't on this computer."), tr("Adds %1 to ChatGPT.").arg(name),
         tr("Adds %1 to ChatGPT.").arg(name), tr("Connected. Restart ChatGPT to start using it.")},
        {tr("Claude"), McpConnect::claudeInstalled, McpConnect::claudeConnected, McpConnect::connectClaude, McpConnect::disconnectClaude,
         tr("Claude isn't on this computer."), tr("Adds %1 to Claude.").arg(name), tr("Adds %1 to Claude.").arg(name),
         tr("Connected. Restart Claude, then ask it in a new chat.")},
    };
    for (const Client& client : clients) {
        auto* row = new QHBoxLayout;
        auto* text = new QVBoxLayout;
        text->setSpacing(2);
        auto* nameRow = new QHBoxLayout;
        nameRow->setSpacing(5);
        nameRow->addWidget(new QLabel(client.name, content));
        auto* dot = new QLabel(content);
        dot->setAccessibleName(tr("Connected"));
        const int size = token("settings.dot");
        dot->setFixedSize(size, size);
        dot->setStyleSheet(QStringLiteral("background: %1; border-radius: %2px;")
                               .arg(Theme::color(QStringLiteral("color.settings.connected")).name())
                               .arg(size / 2));
        nameRow->addWidget(dot);
        nameRow->addStretch(1);
        text->addLayout(nameRow);
        QLabel* status = note({}, content);
        text->addWidget(status);
        row->addLayout(text, 1);
        auto* button = new QPushButton(content);
        button->setObjectName(QStringLiteral("SettingsConnect%1").arg(client.name));
        row->addWidget(button, 0, Qt::AlignVCenter);
        mcp->addLayout(row);
        connect(button, &QPushButton::clicked, this, [client, report] {
            report(client.connected() ? client.disconnect() : client.connect());
        });
        syncs_.append([this, client, dot, status, button] {
            const bool allowed = Automation::access() == Automation::Access::Allowed;
            const bool installed = client.installed(), connected = client.connected();
            dot->setVisible(allowed && connected);
            status->setText(!allowed ? client.offNote : !installed ? client.missing : connected ? client.connectedNote : client.readyNote);
            button->setText(connected ? tr("Disconnect") : tr("Connect"));
            button->setEnabled(allowed && (installed || connected));
        });
    }
    {
        auto* row = new QHBoxLayout;
        auto* text = new QVBoxLayout;
        text->setSpacing(2);
        text->addWidget(new QLabel(tr("Claude Code"), content));
        text->addWidget(note(tr("Paste into a terminal."), content));
        row->addLayout(text, 1);
        auto* copy = new QPushButton(tr("Copy Setup"), content);
        copy->setObjectName(QStringLiteral("SettingsCopySetup"));
        copy->setToolTip(McpConnect::claudeCodeSetup());
        connect(copy, &QPushButton::clicked, this, [copy] {
            QGuiApplication::clipboard()->setText(McpConnect::claudeCodeSetup());
            copy->setText(tr("Copied"));
            QTimer::singleShot(1500, copy, [copy] { copy->setText(tr("Copy Setup")); });
        });
        syncs_.append([copy] { copy->setEnabled(Automation::access() == Automation::Access::Allowed); });
        row->addWidget(copy, 0, Qt::AlignVCenter);
        mcp->addLayout(row);
    }
    // With MCP control off, no AI app can use the editor: the rows are dimmed and show no connection, though what's
    // connected is kept for when it's turned on again.
    offNote_ = note(tr("Turn on Allow MCP control to connect AI apps."), content);
    mcp->addWidget(offNote_);
    mcp->addWidget(problem_);
    syncs_.append([this] {
        const bool allowed = Automation::access() == Automation::Access::Allowed;
        const QSignalBlocker blocker(allow_);
        allow_->setChecked(allowed);
        offNote_->setVisible(!allowed);
    });
    connect(allow_, &QCheckBox::toggled, this, [this](bool on) {
        Automation::setAccess(on ? Automation::Access::Allowed : Automation::Access::Denied);
        refreshConnections();
    });
    page->addStretch(1);
    return content;
}

QWidget* SettingsDialog::buildUpdates(Updater* updater) {
    auto* content = new QWidget(this);
    auto* page = new QVBoxLayout(content);
    const int padding = token("settings.padding");
    page->setContentsMargins(padding, padding, padding, padding);
    page->setSpacing(token("settings.spacing"));
    page->addWidget(heading(tr("Updates"), content));
    QVBoxLayout* software = card(page, content);
    software->addWidget(title(tr("Software Update"), content));
    const auto detail = [&](const QString& label, QLabel* value) {
        auto* row = new QHBoxLayout;
        row->setSpacing(8);
        auto* name = new QLabel(label, content);
        name->setObjectName(QStringLiteral("Secondary"));
        row->addWidget(name);
        row->addWidget(value);
        row->addStretch(1);
        software->addLayout(row);
    };
    detail(tr("Installed version"), new QLabel(Updater::currentVersion(), content));
    auto* checked = new QLabel(content);
    checked->setObjectName(QStringLiteral("SettingsLastChecked"));
    detail(tr("Last checked"), checked);
    const auto showChecked = [checked] {
        const QDateTime last = Updater::lastChecked();
        checked->setText(last.isValid() ? QLocale().toString(last.toLocalTime(), QLocale::ShortFormat) : tr("Never"));
    };
    showChecked();
    software->addWidget(divider(content));
    auto* automatic = new QCheckBox(tr("Check for updates automatically"), content);
    automatic->setObjectName(QStringLiteral("SettingsAutomaticUpdates"));
    automatic->setChecked(updater && updater->checksAutomatically());
    connect(automatic, &QCheckBox::toggled, this, [updater](bool on) {
        if (updater) updater->setChecksAutomatically(on);
    });
    software->addWidget(automatic);
    auto* check = new QPushButton(tr("Check for Updates…"), content);
    check->setObjectName(QStringLiteral("SettingsCheckUpdates"));
    check->setEnabled(updater && !updater->feed().isEmpty());
    connect(check, &QPushButton::clicked, this, [updater] {
        if (updater) updater->checkNow();
    });
    if (updater) connect(updater, &Updater::finished, this, showChecked);
    auto* buttonRow = new QHBoxLayout;
    buttonRow->addWidget(check);
    buttonRow->addStretch(1);
    software->addLayout(buttonRow);
    auto* noFeed = note(tr("This build has no update feed."), content);
    noFeed->setVisible(!updater || updater->feed().isEmpty());
    software->addWidget(noFeed);

    // Which line of releases to follow; switching checks at once and offers that channel's newest build.
    if (Updater::channels().size() > 1) {
        QVBoxLayout* channels = card(page, content);
        channels->addWidget(title(tr("Update Channel"), content));
        auto* group = new QButtonGroup(content);
        const QString current = Updater::channel().id;
        for (const UpdateChannel& channel : Updater::channels()) {
            auto* option = new QRadioButton(channel.name, content);
            option->setObjectName(QStringLiteral("UpdateChannel_") + channel.id);
            option->setChecked(channel.id == current);
            group->addButton(option);
            // The option with its description and branch close under it, indented to its label.
            auto* block = new QVBoxLayout;
            block->setSpacing(token("settings.optionSpacing"));
            block->addWidget(option);
            QStringList about;
            if (!channel.description.isEmpty()) about << channel.description;
            if (!channel.branch.isEmpty()) about << tr("Branch: %1").arg(channel.branch);
            auto* line = note(about.join(QLatin1Char('\n')), content);
            line->setObjectName(QStringLiteral("Secondary"));
            line->setContentsMargins(token("settings.optionIndent"), 0, 0, 0);
            block->addWidget(line);
            channels->addLayout(block);
            connect(option, &QRadioButton::toggled, this, [updater, check, noFeed, id = channel.id](bool on) {
                if (!on || !updater) return;
                updater->setChannel(id);
                const bool hasFeed = !updater->feed().isEmpty();
                check->setEnabled(hasFeed);
                noFeed->setVisible(!hasFeed);
                if (hasFeed && !updater->answer_) updater->checkNow();
            });
        }
    }
    page->addStretch(1);
    return content;
}

} // namespace pe
