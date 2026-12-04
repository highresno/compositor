#pragma once

#include <QString>

// Settings' Connect buttons for AI apps (MCPConnect.swift, from Compositor, MIT; docs/mcp.md): each adds the editor's
// MCP companion to the AI app's own settings, keeping a copy of them as they were the first time, and takes it out
// again. Claude Code is set up with a line pasted into a terminal.
namespace pe::McpConnect {

// The companion next to the editor that AI apps start.
QString helperPath();

// ChatGPT (and Codex): [mcp_servers.<name>] in config.toml in ~/.codex (or $CODEX_HOME).
QString chatGptFolder();
bool chatGptInstalled();
bool chatGptConnected();
QString connectChatGpt();    // Why it couldn't, or empty.
QString disconnectChatGpt();
// config.toml's text with the editor's section added (replacing any there was) or taken out, every other line as it was.
QString tomlAdding(const QString& helper, const QString& text);
QString tomlRemoving(const QString& text);
bool tomlContains(const QString& text);

// Claude: mcpServers.<name> in claude_desktop_config.json in Claude's settings folder.
QString claudeFolder();
bool claudeInstalled();
bool claudeConnected();
QString connectClaude();
QString disconnectClaude();

// Claude Code: the line that adds the companion for every project of this account.
QString claudeCodeSetup();

} // namespace pe::McpConnect
