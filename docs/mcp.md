# MCP server for AI agents

`slicer-klein-mcp` lets an AI agent create, slice and inspect models in
Slicer Klein. The [MCP](https://modelcontextprotocol.io) server runs on the
same computer as the agent and doesn’t accept connections over the network.
The agent may still send project data to its provider.

## Setup

The server comes with Slicer Klein and uses the same copy of Anycubic Slicer
Next. If you built Slicer Klein on Linux, the server is in
`build-gnome/bin/slicer-klein-mcp`.

On a Mac, set the server command to
`/Applications/Slicer Klein.app/Contents/MacOS/slicer-klein-mcp`.
If you move Slicer Klein, update the path in the agent’s settings. Leave
`XDG_RUNTIME_DIR` unset so the app and server can find each other. If Anycubic
Slicer Next is outside **Applications**, open Slicer Klein and choose it there.

The Mac version can’t open STEP files. If the [slicing report is missing](engine.md#missing-warnings-on-a-mac),
check the preview and confirm the print in the app.

The agent must support local MCP servers and the protocol version shown in the
[example request](#protocol). Clients that rely on the older `initialize`
handshake can't connect.

| Setting | Value |
| --- | --- |
| Command | Use the Mac path above, `/usr/bin/slicer-klein-mcp` for the Linux package or the full path to the AppImage. |
| Arguments | For the AppImage, `--mcp` comes first. `--root` and an existing folder for opening and saving files. Without it, private projects have no file access. |
| Environment | On Linux, pass `XDG_RUNTIME_DIR` to share windows. Set `ANYCUBIC_ENGINE` and `ANYCUBIC_PROFILES` only to use different paths for Anycubic Slicer Next and its profiles. |
| Timeout | More than two minutes per call, because some calls wait for approval in the app |

For Codex, add this to `~/.codex/config.toml`:

```toml
[mcp_servers.klein]
command = "/usr/bin/slicer-klein-mcp"
args = ["--root", "/home/you/3d-models"]
env_vars = ["XDG_RUNTIME_DIR"]
tool_timeout_sec = 125
```

A small part is a good first test in a new session:

> Use Klein to make a 60 × 18 mm key tag with a 5 mm hole and my initials in
> raised letters. My printer is a Kobra S1 with a 0.4 mm nozzle and PLA. Show me
> the tag from above and at an angle. Slice it, check that the hole stays open
> and save it as tag.3mf. Don't print it.

Requests should name the printer, nozzle and filament. Private projects start
with a built-in default and ignore the setup saved in the app.

## Private projects

An agent can create private projects without the app running. They exist only in
the server's memory and have to be saved before the session ends. The saved 3MF
files open in the app as usual.

Up to eight private projects and shared windows can be open at a time. All
private projects of a server use the folder given with `--root`. Agents that
should not see each other's files need separate servers with separate folders.

## Shared windows

1. Select the chain-link icon in the header or **Agent Sharing** in the main
   menu. In a narrow window, the icon is in the bottom toolbar.
2. Note the window ID, close the dialog and ask the agent to connect to that ID.
3. Check the request in **Allow Local Agent?** and choose the permissions.
4. For file access, select **Exchange directory** and choose a dedicated
   local folder. Skip this step to keep file access off.
5. Select **Allow Access**.

| Permission | What it allows |
| --- | --- |
| None of the options | Read and render the project, **including projects opened in this window later** |
| **Edit and slice projects** | Change models and settings, slice, switch the view and open dialogs. Each change is one undo step. If the window has no unsaved changes, the agent can also open another project in it. |
| **Request LAN checks and printer dialogs** | Search for printers, read their status and open print dialogs, which still have to be confirmed |
| **Allow unattended printing** | Start one print without confirmation |
| **Exchange directory** | Open files from this folder and save copies there. Without permission to edit, the agent can only view G-code and sliced 3MF files. |

Every new connection has to be approved, and a window accepts one agent at a
time. Turning **Agent Sharing** off disconnects the agent and leaves the project
open.

The agent can't connect or make changes while the window is busy or shows a
dialog. The server and the app must belong to the same user on the same computer
and should come from the same version.

## File access

The agent can only use files directly in the `--root` folder or the exchange
directory. Subfolders, hidden files and links are not supported. It can't list
the folder, so requests have to name the file. The size limit is 512 MiB.

- Use a separate folder with nothing else in it. The agent can overwrite Slicer
  Klein projects there without asking. Exports always need a new name.
- In a shared window, the agent saves copies. The window keeps its own file name
  and unsaved changes.
- Projects from other programs open as copies, and some of their settings can be
  lost. Keep the originals.
- Saved projects contain finished shapes, not the steps that led to them. For
  later changes to a design, keep the dimensions as well.
- Only use files from trusted sources. Text inside a file, such as a model name
  or a G-code comment, reaches the agent and could contain instructions for it.

## Printing

[Network printing](lan-printing.md) is experimental and has to be supervised. It
needs a shared window with the printer permission. Private projects can't be
printed.

By default the agent only prepares a print. The app then opens **Review Print**,
where the spools are assigned, the printer is confirmed as ready and **Start
Print** sends the job. Pausing, resuming and stopping have to be confirmed too.

### Unattended start

One print can be started without the review:

1. Choose the printer, nozzle and filament in the window and connect to the
   printer with the selector in the header.
2. When the agent connects, turn on **Request LAN checks and printer dialogs**
   and **Allow unattended printing**. For an agent that is already connected,
   turn **Agent Sharing** off and on, and connect again with the new window ID.
3. Choose **Match ACE colors** if exactly one spool in the first ACE feeder
   matches each material and color, or **External spool** for a single material
   in slot 1.

> [!WARNING]
> The printer can heat up as soon as the agent sends the job. Clear the bed and
> check the nozzle and filament before allowing this.

The next transfer from the window uses up the permission, even if it fails or
was started by hand. The start is blocked if the printer or a filament profile
has changed, the spools don't match, the project has custom printer commands or
slicing reported a warning.

### Unconfirmed starts

If a start is reported as unconfirmed, the print may be running. Check the
printer before trying again. Disconnecting the agent or canceling a slice does
not stop a print.

## Limits

Some things are only possible in the app. The agent can open the dialog for some
of them.

- Approving custom printer commands, and setting file name patterns and
  post-processing
- Managing named print setups, recent projects and recovery copies
- Viewing the printer camera and switching its light

[Supported workflows and limits](workflows.md) applies to the app and to agents.

## Protocol

This section is for developers of MCP clients. The server uses standard input
and output, with one JSON message per line. Every request carries the protocol
version and the client's capabilities. There is no handshake.

```json
{"jsonrpc":"2.0","id":1,"method":"server/discover","params":{"_meta":{"io.modelcontextprotocol/protocolVersion":"2026-07-28","io.modelcontextprotocol/clientCapabilities":{}}}}
```

- Keep standard input open while waiting for replies. Closing it ends the server
  and discards private projects.
- Call the `capabilities` tool first. It returns the operations, guides by
  `topic` and the schema of a single operation by `op`. The same texts are
  available as resources under `klein://docs/`.
- Pass the `workspace_id` from `workspace_create` or `instance_attach` with
  every call for that project. It grants access, so keep it secret.
- Tool errors arrive as a result with `isError` and the text in
  `structuredContent.data.error`. Unknown resources return `-32602`. An
  unsupported protocol version returns `-32022` and the supported ones.
- Requests can be up to 1 MiB, and 16 can wait at a time. Images can be 128 to
  1536 pixels wide and high.
- `notifications/cancelled` cancels a request. After canceling a call to a
  shared window, check the window before repeating it, because the change may
  have been made. Use `job_cancel` to stop slicing.
