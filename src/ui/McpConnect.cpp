#include "ui/McpConnect.h"

#include "automation/AutomationProtocol.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

namespace pe::McpConnect {

namespace {

QString header() { return QStringLiteral("[mcp_servers.%1]").arg(Automation::serverName()); }

QString readText(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
}

bool writeText(const QString& path, const QByteArray& data) {
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size() && file.commit();
}

// The settings as they were before the editor first changed them, kept beside them.
void keepOriginal(const QString& path) {
    const QString backup = QStringLiteral("%1.before-%2").arg(path, Automation::serverName());
    if (QFile::exists(path) && !QFile::exists(backup)) QFile::copy(path, backup);
}

QString claudeConfig() { return QDir(claudeFolder()).filePath(QStringLiteral("claude_desktop_config.json")); }

} // namespace

QString helperPath() {
#ifdef Q_OS_WIN
    return QDir::toNativeSeparators(QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral(PE_MCP_NAME ".exe")));
#else
    return QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral(PE_MCP_NAME));
#endif
}

// MARK: ChatGPT

QString chatGptFolder() {
    const QString home = qEnvironmentVariable("CODEX_HOME");
    return home.isEmpty() ? QDir::home().filePath(QStringLiteral(".codex")) : home;
}

bool chatGptInstalled() { return QFileInfo(chatGptFolder()).isDir(); }

bool chatGptConnected() { return tomlContains(readText(QDir(chatGptFolder()).filePath(QStringLiteral("config.toml")))); }

bool tomlContains(const QString& text) {
    const QString wanted = header();
    for (const QString& line : text.split(QLatin1Char('\n')))
        if (line.trimmed() == wanted) return true;
    return false;
}

QString tomlRemoving(const QString& text) {
    const QString wanted = header();
    const QString nested = wanted.chopped(1) + QLatin1Char('.');
    QStringList kept;
    bool skipping = false;
    for (const QString& line : text.split(QLatin1Char('\n'))) {
        const QString trimmed = line.trimmed();
        if (trimmed.startsWith(QLatin1Char('['))) skipping = trimmed == wanted || trimmed.startsWith(nested);
        if (!skipping) kept << line;
    }
    while (!kept.isEmpty() && kept.last().trimmed().isEmpty()) kept.removeLast();
    return kept.join(QLatin1Char('\n'));
}

QString tomlAdding(const QString& helper, const QString& text) {
    QString result = tomlRemoving(text);
    if (!result.isEmpty()) result += QStringLiteral("\n\n");
    QString quoted = helper;
    quoted.replace(QLatin1Char('\\'), QStringLiteral("\\\\")).replace(QLatin1Char('"'), QStringLiteral("\\\""));
    return result + QStringLiteral("%1\ncommand = \"%2\"\nstartup_timeout_sec = 30\ntool_timeout_sec = 300\n").arg(header(), quoted);
}

QString connectChatGpt() {
    if (!chatGptInstalled()) return QCoreApplication::translate("McpConnect", "Open ChatGPT once first, so it makes its settings, then connect.");
    const QString config = QDir(chatGptFolder()).filePath(QStringLiteral("config.toml"));
    keepOriginal(config);
    if (!writeText(config, tomlAdding(helperPath(), readText(config)).toUtf8()))
        return QCoreApplication::translate("McpConnect", "Couldn’t add the editor to ChatGPT's settings.");
    return {};
}

QString disconnectChatGpt() {
    const QString config = QDir(chatGptFolder()).filePath(QStringLiteral("config.toml"));
    if (!QFile::exists(config)) return {};
    if (!writeText(config, (tomlRemoving(readText(config)) + QLatin1Char('\n')).toUtf8()))
        return QCoreApplication::translate("McpConnect", "Couldn’t take the editor out of ChatGPT's settings.");
    return {};
}

// MARK: Claude

QString claudeFolder() {
#if defined(Q_OS_WIN)
    return QDir(qEnvironmentVariable("APPDATA")).filePath(QStringLiteral("Claude"));
#elif defined(Q_OS_MACOS)
    return QDir::home().filePath(QStringLiteral("Library/Application Support/Claude"));
#else
    const QString config = qEnvironmentVariable("XDG_CONFIG_HOME");
    return QDir(config.isEmpty() ? QDir::home().filePath(QStringLiteral(".config")) : config).filePath(QStringLiteral("Claude"));
#endif
}

bool claudeInstalled() { return QFileInfo(claudeFolder()).isDir(); }

bool claudeConnected() {
    const QJsonObject config = QJsonDocument::fromJson(readText(claudeConfig()).toUtf8()).object();
    return config[QStringLiteral("mcpServers")].toObject().contains(Automation::serverName());
}

QString connectClaude() {
    if (!claudeInstalled()) return QCoreApplication::translate("McpConnect", "Open Claude once first, so it makes its settings, then connect.");
    const QString path = claudeConfig();
    const QString text = readText(path);
    QJsonParseError parse{};
    QJsonObject config = text.trimmed().isEmpty() ? QJsonObject() : QJsonDocument::fromJson(text.toUtf8(), &parse).object();
    if (parse.error != QJsonParseError::NoError) return QCoreApplication::translate("McpConnect", "Claude's settings file couldn't be read.");
    QJsonObject servers = config[QStringLiteral("mcpServers")].toObject();
    servers[Automation::serverName()] = QJsonObject{{QStringLiteral("command"), helperPath()}, {QStringLiteral("args"), QJsonArray()}};
    config[QStringLiteral("mcpServers")] = servers;
    keepOriginal(path);
    if (!writeText(path, QJsonDocument(config).toJson(QJsonDocument::Indented)))
        return QCoreApplication::translate("McpConnect", "Couldn’t add the editor to Claude's settings.");
    return {};
}

QString disconnectClaude() {
    const QString path = claudeConfig();
    QJsonObject config = QJsonDocument::fromJson(readText(path).toUtf8()).object();
    QJsonObject servers = config[QStringLiteral("mcpServers")].toObject();
    if (!servers.contains(Automation::serverName())) return {};
    servers.remove(Automation::serverName());
    config[QStringLiteral("mcpServers")] = servers;
    if (!writeText(path, QJsonDocument(config).toJson(QJsonDocument::Indented)))
        return QCoreApplication::translate("McpConnect", "Couldn’t take the editor out of Claude's settings.");
    return {};
}

QString claudeCodeSetup() {
    QString helper = helperPath();
#ifdef Q_OS_WIN
    const QString quoted = QLatin1Char('"') + helper + QLatin1Char('"');
#else
    const QString quoted = QLatin1Char('\'') + helper.replace(QLatin1Char('\''), QStringLiteral("'\\''")) + QLatin1Char('\'');
#endif
    return QStringLiteral("claude mcp add --scope user %1 -- %2").arg(Automation::serverName(), quoted);
}

} // namespace pe::McpConnect
