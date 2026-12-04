#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include <optional>

// What AI apps can ask the editor to do over MCP (docs/mcp.md; EditorAutomation.swift and CompositorMCP/main.swift,
// from Compositor, MIT): the tools and their argument schemas, checked by the companion before anything reaches the
// app, and how the companion finds the app. Shared by the editor and `photoeditor-mcp`, so it needs only Qt Core.
namespace pe::Automation {

// Every tool, in the order tools/list gives them: name, description, inputSchema and annotations.
const QJsonArray& tools();
std::optional<QJsonObject> tool(const QString& name);
// Why `value` doesn't fit `schema` ("Invalid width."), or empty when it does.
QString validate(const QJsonValue& value, const QJsonObject& schema, const QString& label);

// The MCP server's name in AI apps' settings: the display name, lower case ("compositor").
QString serverName();
// The local socket the running editor listens on: private to this account (a named pipe on Windows).
QString socketName();
// Largest request line the companion takes, and largest request it sends on.
constexpr qsizetype requestLimit = 256 * 1024;

// Allow MCP control (Settings › General): asked the first time an AI app tries, until it's set.
enum class Access { Undecided, Allowed, Denied };
Access access();
void setAccess(Access value);

} // namespace pe::Automation
