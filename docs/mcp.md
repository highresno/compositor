# MCP: working in the editor from AI apps

AI apps that speak the Model Context Protocol (MCP), such as ChatGPT, Claude and Claude Code, can work in the editor: open and make projects, add layers, text and shapes, paint, adjust, mask, preview, export and save. They work in the window you see, in its normal undo history. (Ported from Compositor's docs/mcp.md, MIT.)

## Connect

1. In **Edit › Settings… › General**, turn on **Allow MCP control**.
2. Under **Add … to your AI app**:
   - **ChatGPT**: click **Connect**, then quit and reopen ChatGPT. The editor adds itself to `config.toml` in `~/.codex` (or `$CODEX_HOME`), keeps a copy of the file as it was (`config.toml.before-compositor`), and **Disconnect** takes it back out.
   - **Claude**: click **Connect**, then restart Claude. The editor adds itself to `claude_desktop_config.json` in Claude's settings folder (`%APPDATA%\Claude` on Windows, `~/.config/Claude` on Linux), keeping a copy as it was; **Disconnect** takes it out.
   - **Claude Code**: click **Copy Setup** and paste the line into a terminal.
3. Ask your AI app to do something in the editor.

Each connection starts `photoeditor-mcp`, a small program installed next to the editor, so nothing else needs installing. If the editor moves, connect again.

If Allow MCP control is off, the editor asks the first time an AI app tries to use it, and remembers your answer. Turning it off blocks new requests, including from AI apps that are still running.

## How it works

The AI app starts `photoeditor-mcp` and talks to it over stdin and stdout. It checks each tool call's arguments against the tool's schema, checks paths (a file to import or open must exist; an export or copy goes only to a new path in an existing folder, never over anything), and hands the call to the running editor over a local socket (a named pipe on Windows) that only your account can open. If the editor isn't running it's started. The editor answers on the same connection.

Nothing listens on the network. Projects hold no MCP data. The setting applies to every AI app under your account, so connect only AI apps you trust with your projects.

## Typical workflow

1. Call `list_projects`. Pick the tab to work in and call `select_project` if it isn't active. Use `new_project` for a blank canvas or `open_project` for a saved project.
2. Call `get_project` for the canvas size, layer IDs, layer order and current settings. Most tools take the active project's ID. If someone switches tabs midway, later calls are refused until `select_project`.
3. Import media, add text or shapes, paint, transform layers, change their appearance, or work with masks and selections. `list_commands` and `run_command` reach the editor's Image, Layer, Select, Filter and View menus and its tools. A command that opens a panel or dialog brings the editor forward for you to finish it.
4. Call `preview` to see the canvas. Use `undo` and `redo`, `export_png` for a flattened image, or `save_project_copy` for a layered copy. `save_project` saves a project that already has a file. To keep working in a new file, save a copy and open it.

GIFs and movies import as layers; GIF frames and timing have their own tools. Movies stay linked to their original files: use the timeline in the app to play and scrub them.

The editor refuses edits while a panel or dialog waits for you. Some imports, such as RAW development and Photoshop files, need you in the app. If a call times out, check the project before trying again.
