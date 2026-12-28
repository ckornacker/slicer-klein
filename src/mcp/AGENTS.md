# MCP server

`slicer-klein-mcp` speaks MCP over standard input and output. A client works in
private projects inside the server process, or in a desktop window that the
user has shared, which the server reaches through a Unix socket.
[docs/mcp.md](../../docs/mcp.md) is the user documentation.

| File | Role |
| --- | --- |
| `Server.cpp` | Reads and answers JSON-RPC messages, runs different workspaces in parallel |
| `Connection.cpp` | Finds the private project or window socket for a workspace ID |
| `Catalog.cpp` | Tool schemas, descriptions, guides and input validation |
| `Commands.cpp` | The operations of `edit_preview` |
| `Session.cpp` | Drafts, slicing jobs and handles of one workspace |
| `Render.cpp` | Images for clients, drawn without a display |
| `../gnome/Sharing.cpp` | The window's side of the socket and the permission dialog |
| `../gnome/PrinterTools.cpp` | Printer requests from clients |

## Tool descriptions

An agent sees the schemas, descriptions and guides in `Catalog.cpp`, plus
the `instructions` text in `Server.cpp`. It doesn't see this repository. When
behavior changes, change that text in the same commit and put limits into the
schema, so that a wrong call fails with a useful message. Keep descriptions
short, because clients load all of them at the start.

`catalog_version` contains a hash of the tool definitions, so a change to them
needs no manual update. Raise `bridge_version` in `Connection.hpp` when the
messages between server and window change, because the two programs can come
from different builds.

The supported protocol revision is the `version` constant in `Server.cpp`. The
example request in `docs/mcp.md` and `tests/McpTests.py` repeat it, so change
all three together.

## Rules for edits, IDs and permissions

- Standard output carries the protocol. Write everything else to standard
  error.
- Edits end in `prepare_edit` and `commit_edit`, as in the app. Validate input
  on the side that owns the document, since a window can't trust the server.
- Every change to a project names the `document_id` and `expected_generation`
  it is based on. Reject it if the document has moved on, so that a client
  can't overwrite work it has not seen.
- Workspace IDs grant access. Don't list them or put them into error messages.
- A failed request to a window returns an error. It must not fall back to a
  private project.
- Only the user grants access, in the desktop dialog. The server has no printer
  transport, and printer replies contain only the fields allowed in
  `PrinterTools.cpp`.
- `Server.cpp` and the application can use different versions of nlohmann JSON.
  Pass serialized text across `Connection.hpp`, never JSON objects.

## Update cxxmcp

The server uses only the protocol part of the library and has its own input
loop, because clients may call a method without a handshake and send their
capabilities with every request. After an update, check direct calls, invalid
metadata, private cache hints and shutdown when standard input closes.

## Tests

`mcp-stdio` covers the protocol and `gnome-mcp-ipc` the socket. Both take
seconds and need neither engine nor display. `mcp-project` edits and slices
with the engine. `gnome-mcp` and `gnome-mcp-print` test sharing, permissions
and printing in a real window with a simulated printer.
