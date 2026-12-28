# Slicer Klein MCP server

`slicer-klein-mcp` runs on Linux as a local [Model Context Protocol](https://modelcontextprotocol.io/docs/2026-07-28/getting-started/intro)
server. An agent can create a project without opening the desktop, or work
in a window you explicitly share. Multiple projects and windows can stay
open on one connection. Save private projects to 3MF before closing them
or stopping the server. Printing requires the desktop and a person at the
printer.

## Build and connect

Start with the [desktop prerequisites](../docs/building.md) and
the separately installed Anycubic engine and profiles. The default build
uses CMake 3.23+ and a C++17 compiler.

```sh
cmake --preset gnome
cmake --build --preset gnome --parallel 3
realpath build-gnome/bin/slicer-klein-mcp
```

The desktop target builds the stdio server and sharing UI. The server
runs only when launched. Sharing requires an explicit grant in GTK. If a
build directory previously cached `KLEIN_MCP=OFF`, pass `-DKLEIN_MCP=ON`
when reconfiguring to enable both. For an offline build add
`-DFETCHCONTENT_SOURCE_DIR_CXXMCP=/absolute/path/to/cxxmcp-1.3.0`
alongside the Manifold override. For STEP/STP import, install the optional
`slicer-klein-step` helper beside the server.

For [Codex](https://developers.openai.com/codex/mcp/), use the executable's
absolute path in the MCP server entry in `~/.codex/config.toml`. Replace
the example paths. Omit `args` to disable private project file exchange.
The exchange directory must already exist. Pass `XDG_RUNTIME_DIR` through
for desktop sharing. If using a custom engine installation, also pass
`ANYCUBIC_ENGINE` and `ANYCUBIC_PROFILES` from the trusted launch environment.

```toml
[mcp_servers.klein]
command = "/absolute/path/to/build-gnome/bin/slicer-klein-mcp"
args = ["--root", "/absolute/path/to/klein-exchange"]
env_vars = ["XDG_RUNTIME_DIR"]
tool_timeout_sec = 125
```

Start a new client session. Try this first without connecting a printer.

> Use Klein to make a 60 × 18 mm key tag with a 5 mm hole and raised
> lettering K4. Show the draft from above and at an angle. Check the
> dimensions, commit it once and slice for the Kobra 4 with the 0.4 mm
> nozzle and PLA. Show the first and last layers and check that the hole
> is open. Save tag.3mf in the exchange directory. Stop before printing.

## Choose a workspace

1. Call `workspace_create` with `{}` for a blank project using the default profile or supply
   an installed `machine` profile. To work on an open desktop document,
   use [instance_attach](#work-in-a-desktop-window) instead.
2. Keep the returned `workspace_id`. Include it in every tool call for
   this project, including reads, renders, job polling and printer review.
   Each workspace has its own document, history, draft, rendered frame,
   slice job and permissions. You can interleave calls on different IDs.
   Requests for the same ID run in arrival order.
3. Call `project_inspect` with that ID before editing. The workspace stays
   the same when opening a different document. Refresh `document_id` and
   `generation` after opening, creating or editing a document.
4. Save the private project, then call `workspace_close` with only its
   `workspace_id`. To discard unsaved private changes intentionally,
   include `discard: true`, `document_id` and the current `expected_generation`.
   Closing a shared workspace disconnects the agent and leaves GTK open.

Workspace IDs grant access. Keep them private. Only explicitly shared
desktop instance IDs are listed. Up to eight workspaces can be open or
awaiting approval in a server process. IDs expire on close or server exit.
Reopen saved files in a new workspace after restarting. Private workspaces
share the file directory granted by `--root`. Use a separate process and
directory for each trust boundary.

Clients migrating from the earlier prototype should remove any assumption
of a current project. Replace empty `instance_attach` calls with
`workspace_close` and pass the appropriate ID on subsequent requests.
Use matching builds of the server and desktop for the local bridge.

## Work in a desktop window

1. Launch the MCP-enabled `slicer-klein`. Select the chain-link icon in
   the header (bottom toolbar in narrow windows) or **Agent Sharing** in
   the main menu. Note the window ID and close the information dialog.
2. Ask the agent to call `instances_list` and pass that ID as `instance_id`
   to `instance_attach`. Only explicitly shared windows appear. The request
   waits up to two minutes for a response.
3. Check the local process ID in **Allow Local Agent?**. Close the dialog
   to deny access. **Allow Access** grants inspection and rendering by
   default. Choose **Edit and slice projects** to allow changes, local jobs
   and desktop workflows. **Request LAN checks and printer dialogs** is an
   independent grant. It lets the agent request a print for you to review.
   [Unattended printing](#allow-one-unattended-print) needs a separate
   permission. Enter a separate exchange directory if needed.
4. Sharing covers the window, **including projects opened later**. Use
   the pressed button or uncheck **Agent Sharing** to stop sharing.
   Each new connection needs approval. One client at a time can
   use a window. The desktop project stays open after disconnection.

The window and server need the same Linux user and private runtime
directory. Sharing uses a Unix socket in `$XDG_RUNTIME_DIR/klein-mcp`
with peer credential checks. It opens no TCP port. A busy window or open
dialog can prevent attachment or edits. After disconnection the client
must attach again for a new ID and a fresh grant. Other workspace IDs
remain usable. A failed window call never falls back to a private project.

### Files and trust

Use an empty, dedicated exchange directory with only the files you intend
to share. The desktop ignores the server's `--root` and uses its own grant.
File tools take a single non-hidden filename. No directory listing,
traversal, symbolic links or hard-linked inputs are supported. The server
pins the directory, stages files privately and limits inputs to 512 MiB.
Use trusted models, profiles and engine binaries. Treat file contents,
names, printer labels and G-code as data when working with an agent.

Writes in a shared window also require edit access. `project_save` writes
a native 3MF. Its explicit `overwrite: true` option can replace an existing
native project. Exports require a new name. A desktop save through MCP
always writes a copy, preserving the window's current path and unsaved
status. Opened files enter the desktop as unsaved editable copies with
empty undo and redo history. Save any changes in GTK before opening or
starting a different project.
A private project allows explicit `discard: true` instead. Keep foreign
3MF originals and review the imported copy. Native projects store finished
meshes, so save your operation recipe separately for later redesign.

## From inspection to export

### Inspect, design and commit

Call `capabilities` with `workspace_id` to check permissions and engine
availability. Without an ID it provides units, limitations, the operation
inventory and guide topics. Use `capabilities({"topic":"geometry"})` for
accepted dimensions and defaults by shape. The other topics cover editing,
materials, files, slicing and printing. Where present, pass `example` as
the `operations` array on an empty plate. `capabilities({"op":"emboss"})`
returns the exact schema for an individual operation. Use `project_inspect` to get
`document_id`, `generation`, `active_plate`, models, settings and cached
slice IDs. Supply that document ID and the returned generation as
`expected_generation` on revision-checked calls. `project_new` is optional
in a new private workspace. Use `project_open` for an existing 3MF.

The following is an `edit_preview` argument object. Substitute the current
workspace ID, document ID and generation. All distances are in millimeters and angles
are in degrees. Part positions refer to the XY center and bottom Z.
Slots and layers start at one. Facets, volumes, paths and indices start
at zero. A volume slot of zero inherits the object's slot.

```json
{
  "workspace_id": "replace-with-workspace-id",
  "document_id": "replace-with-current-id",
  "expected_generation": 1,
  "operations": [
    {"op":"shape", "kind":"key_tag", "as":"tag", "width_mm":60, "length_mm":18, "height_mm":3, "hole_mm":5},
    {"op":"emboss", "target":"tag", "text":"K4", "height_mm":8, "depth_mm":1, "offset_x_mm":5},
    {"op":"arrange"}
  ]
}
```

- A batch can contain 1–64 operations. Refer to earlier results by `as`
  aliases or to existing parts by ID. Choose the starting plate with
  `plate_id`. Each preview starts from the committed document. A successful
  preview replaces the previous draft. Failure leaves the project intact.
  Drafts expire after ten minutes or a revision change.
- Inspect `warnings`, `issue`, `invalidated`, `aliases` and model bounds.
  Use `project_inspect`, `settings_list`, `model_inspect` or `render_view`
  with `draft_id` for details. `model_inspect` accepts a model ID as
  `target`. Request `facets: true` for triangle vertices and paint channels
  or `contact_with` for a lower model to check contact against.
- Call `edit_commit` with the same revision fields, `draft_id` and a fresh
  caller-generated `operation_id`. Set `accept_warnings: true` only after
  checking any losses. A commit creates one undo step. An exact retry can
  return the original receipt from a bounded cache of 64 operations.
  Reinspect after a conflict. `history_move` with `direction` set to
  `undo` or `redo` advances the generation and clears cached results.
- `profiles_list` returns installed IDs and compatible selections. Each
  machine includes its model, nozzle, bed size, `lan_printing` and
  `automatic_filament_changes`. Check `compatible_slots` for the current PLA setup.
  `settings_list` accepts `search`, `plate_id`, `target`, `volume` and
  `z_mm`. It returns bounds, options, effective values, origins and valid
  scopes. Settings are strings. An empty string clears an override.
  Follow `next_offset` in paged responses with `offset` and `limit`
  (up to 200). Use the returned offsets even when filtering moves.

### See the models and the toolpaths

`render_view` returns an inline PNG and the matching projection, scale,
basis vectors and legend. Use `view` with `home`, `top`, `bottom`, `left`,
`right`, `front`, `back` or `orbit`. Orbit accepts `yaw_deg` and
`pitch_deg`. Use `target` to isolate one part, `fit_bed` to check placement
or `center_mm` and `zoom` to inspect a small feature. The independent
orthographic renderer works without a display and leaves GTK's camera
alone. It shades model triangles and draws toolpaths from the engine's
actual output. Modifiers are shown as separate colored geometry. Check
the sliced layers for their effect on material deposition.

Pass the latest model `frame_id`, `x_px` and `y_px` to `pick_surface`.
Pixels start at the upper left. Add `to_px: [x,y]` for a second hit and
3D distance. The returned `target`, `facet` and `point_mm` support
workplane placement, orientation and painting. Render again if the frame
has been replaced or the project changed. Slice images are for inspection.
Use `slice_inspect` for exact extrusion coordinates and G-code lines.

### Slice and export

1. Check the active plate's issues, profiles and command approval. Call
   `slice_start` with the revision and optionally a `plate_id` or `all: true`.
   Poll `job_status` with its `job_id` until `complete`, `cancelled` or
   `failed`. Use `job_cancel` to stop local slicing. One job is retained
   per workspace. Collect the last job before starting another there.
2. The status call publishes a completed batch only if the document,
   generation, plate IDs and inputs still match. No partial batch is
   published. Unaffected existing results can survive edits to other
   plates. Use a current `slice_id` from the job or project summary.
3. Check `slice_inspect` for warnings, bounds, layers and estimates.
   Request `detail` of `moves` or `events` for precise inspection.
   Use `render_view` with `slice_id`, `layer` and optional inclusive
   `end_layer`. Filter by feature or slot, change `color_by`, and overlay
   travel, retract, prime, wipe or seam events. Inspect layer 1 and the
   last layer. The example uses 20 layers at the standard 0.20 mm setting.
4. Use `project_save` for editable 3MF. `export_file` supports `generic`
   and `vendor` 3MF, `setup` JSON and `stl`. Supply `slice_id` for `gcode`,
   `package` (sliced 3MF) or `paths` (OBJ). `viewer_open` reads an external
   G-code or sliced 3MF separately. Choose `package_plate` if prompted.
   External results cannot be sent to a printer.

## Supervised printing

Use the [experimental LAN workflow](../docs/lan-printing.md)
only with explicit authorization and supervision. The private server has
no printer transport. A connected client needs the window's printer grant.

Check `capabilities.printing` first. Without a grant the only field is
`granted: false`. With a grant, `connected` indicates a live watch and
`preview_ready` indicates a current Preview for a LAN-capable profile. The remaining flags
describe which checks are available. Reading capabilities never connects.

### Select and monitor a printer

Call `printer_request` with one of these actions. Use the returned opaque
`printer_id` only within the current desktop connection.

| Action | Behavior |
| --- | --- |
| `last` | Reuse the live printer, otherwise check the single address last selected by the user. |
| `check` | Probe the addresses configured in LAN Printers. An empty address list is an error. |
| `discover` | Explicitly search the LAN for printers. |
| `status` | Supply `printer_id` to select one result and share its live watch. Further reads reuse that watch. |
| `refresh` | Supply `printer_id` to reconnect and verify device identity. A mismatch requires a new check. |
| `monitor` | Supply `printer_id` to open the header printer list. The header follows the selected printer through idle and active jobs. |
| `colors` | Supply `printer_id` to open **Loaded Spools**. The user chooses where to apply the colors. |
| `history` | Open the local list of accepted starts in GTK. |

Allow at least a second between network checks. A fresh check replaces
the candidate list and releases an agent-owned watch. The app declines
new checks while a local printer is connected, even while idle. Use `last`
and `status` to reuse it. The user can disconnect in the bottom-right
Printer Actions menu without stopping the job. Use `refresh` after disconnect
to recheck a known device or `last` to select again.
Agent queries leave saved addresses unchanged.

Read `live` and `age_ms` alongside the status. A local watch stays live during
review. An agent-only watch hands its connection to review. During
transfer the last sample is marked offline. Metrics can include bed and nozzle
temperatures in °C, progress in percent, remaining minutes, current layer,
total layers and a printer error code. Missing metrics are unknown. Spool
box and slot indices are zero-based. Addresses, device fingerprints, job
filenames, raw reports and credentials stay local. The printer camera and
light are available only in the desktop UI. MCP cannot inspect or operate
them. Project and slice PNG rendering works independently.

### Request a print or control

1. Select the active plate in Preview. `desktop_view` can do this
   with edit permission. Check the current printer report's `can_start_review`.
2. Call `print_request_review` with the revision, current project `slice_id`
   and `printer_id`. The user chooses spools, verifies physical readiness
   and presses **Start Print** in GTK. The native service checks the actual
   reviewed G-code, printer and spools again. Only the user can approve
   custom commands in **Output Settings**. Post-processed and external
   copies stay separate from the printable result.
3. Read `review_status` with the latest `review_id`. A review can be
   `pending`, `dismissed` or `unavailable`. After approval, `transferring`
   can lead to `accepted`, `refused`, `invalidated`, `cancelled`,
   `unavailable` or `unconfirmed`. Acceptance confirms the start only.
   **Never retry a transfer automatically.** An unconfirmed job may
   already be running. Check the printer before taking further action
   and supervise the first layer.
4. To request `pause`, `resume` or `stop`, read `status` and check its
   corresponding `can_*` flag. Pass both `printer_id` and the live
   `job_id` to `printer_request`. This job handle is separate from local
   slicing jobs. A new task or watch invalidates it. Each control needs
   human confirmation. The response `requested` means the dialog was
   opened. Check status again to learn the outcome.

Disconnecting revokes pending approvals, cancels an agent-owned search
and releases its background watch. User-owned views and searches remain
open. Disconnecting or cancelling a tool or slice never stops a print.

### Allow one unattended print

This permission skips the **Review Print** dialog for one explicit start
attempt. The printer can start heating immediately. Check the bed, nozzle
and loaded filament before granting access and stay nearby to supervise.

1. In this window choose the intended printer, nozzle and filament. Use
   the selector beside **Slice Plate** or **Print…** in the header to
   connect and verify the printer's identity. A saved address alone cannot
   authorize a start.
2. On a new connection, enable **Request LAN checks and printer dialogs**,
   verify the printer and filament profiles shown under **Allow unattended
   printing**, then enable that switch. Choose **Match ACE colors** for a
   unique matching material and color per spool in the first ACE, or
   **External spool** for one material in project slot 1. Select **Allow Access**.
3. Check `unattended_print` on attach or in workspace `capabilities`.
   `printing.unattended_source` identifies the approved source. Open the
   current project slice in Preview. Call `printer_request` with `last`
   and then `status` for the returned `printer_id`. Check
   `can_start_unattended`. A changed printer, mismatched profiles or
   spools, custom commands or slice warnings prevent a direct start.
4. To start immediately, call `print_start_unattended` with `workspace_id`,
   `document_id`, `expected_generation`, `slice_id` and `printer_id`.
   Poll `review_status` with the returned `review_id`. A transfer attempt
   in this window consumes the permission even if the outcome is uncertain.
   **Never retry automatically.** Disconnecting revokes unused permission.

`print_request_review` always opens the supervised workflow. Printer
controls still require individual confirmation. A private workspace cannot
print.

## Agent access by workflow

The numbers refer to the [57-workflow comparison](../GNOME-FEATURE-GAPS.md).
The table mixes tools with operations for `edit_preview`. Call `capabilities`
without arguments to list the operations. UI actions use
`desktop_request` with an allowlisted `action`. A request to open a
dialog reports that it was requested. The user completes the dialog.
Use `project_inspect` to check the outcome before continuing.

| Groups | Agent access and limits |
| --- | --- |
| 1–3 | `import` for models and archives, `project_open` for 3MF and supported settings. Foreign-project limitations match the native importer. |
| 4–8 | `project_save`, `export_file`, `viewer_open`, `replace` with a fresh file, `history_move`. Recent projects, recovery, save paths and separate STLs have desktop workflows. |
| 9–13 | `duplicate` with count, fill or destination, `delete`, `reorder`, `transform`, `resize`, `stack`, `orient` and `arrange`. Copies are independent. |
| 14–16 | `render_view`, `pick_surface`, `desktop_view`, `model_inspect`, `clean`, `plate`, `add_plate`, `duplicate_plate`, `select_plate` and `remove_plate`. Perspective, labels and handles are desktop controls. |
| 17–18 | `split`, `group`, `assemble`, `separate`, `volume`, `cut`, `union`, `subtract`, `intersect`. Cuts use XYZ axes. |
| 19–20 | `shape` covers the ten structures, including the sample tag. `join`, `pocket`, `hole`, `text`, `emboss`, `engrave`, `simplify`, surface measurements and scaling. Reliefs use planes. |
| 21–24 | `settings`, `ranges`, `volume`, `adaptive`, `curve`, `paint`, `ear`. Support, seam and fuzzy skin marks apply to whole triangles. |
| 25–29 | `material`, `transform`, `refine`, `paint`, `order` and `purge` for colors, compatible materials, slot order, tower and directed flushing volumes. |
| 30–31 | `profile`, `profiles_list`, `setup` and JSON export. Manage named setups in GTK. Saving a new desktop default stays local. |
| 32–36 | Search `settings_list` for quality, strength, support, adhesion, cooling, motion and special modes. Apply supported values by scope. |
| 37–38 | `commands` and `layer_action` draft code. Output naming and post-processing stay in GTK. `calibration` generates three comparison plates. |
| 39–40 | `slice_start`, `job_status`, `job_cancel`, per-result exports and the desktop export-all dialog. |
| 41–46 | `slice_inspect`, `render_view`, `layer_action`, `viewer_open` and desktop trace and diagnostics. Estimates depend on available G-code metadata. |
| 47 | No vendor account login or pairing. |
| 48–51 | `printer_request`, `print_request_review`, `print_start_unattended`, `review_status` and the supervised LAN controls described above. |
| 52–54 | Local history dialog only. Printer file management, vendor collections and farm scheduling are unavailable. |
| 55–57 | Desktop versions, preferences, shortcuts, help, about and diagnostics. Installation and updates stay with the user. |

## Protocol and implementation

The server implements the [2026-07-28 versioning rules](https://modelcontextprotocol.io/specification/2026-07-28/basic/versioning)
over [stdio](https://modelcontextprotocol.io/specification/2026-07-28/basic/transports/stdio).
Send one UTF-8 JSON-RPC message per line. Keep stdin open while waiting
for replies. EOF initiates shutdown and drops queued work. Discovery is
optional. Each request carries its own protocol version and client
capabilities in `params._meta`. Client identity is optional. This discovery request needs no handshake.

```json
{"jsonrpc":"2.0","id":1,"method":"server/discover","params":{"_meta":{"io.modelcontextprotocol/protocolVersion":"2026-07-28","io.modelcontextprotocol/clientCapabilities":{}}}}
```

The same metadata applies to `ping`, `tools/list`, `tools/call`, resource
and prompt methods. An unsupported version returns `-32022`. An earlier
client that requires `initialize` needs upgrading. No HTTP, subscriptions
or task extensions are advertised.

Tool replies use `resultType: "complete"`, `structuredContent.data` and an
equivalent JSON text block. `render_view` adds an image block. Inspect
`isError` and `data.error` for application failures. Invalid RPC messages
use protocol errors. A request can include a progress token. Cancel an
in-flight request with `notifications/cancelled` and its request ID.
Cancellation is best effort. A canceled desktop call can disconnect the
bridge. Check the window before repeating a change. A returned job ID
has a separate lifetime and cancellation method.

Use `klein://docs/capabilities`, `klein://docs/guides/{topic}` and
`klein://docs/operations/{op}` for JSON documentation. Compare
`catalog_version` with the server version to identify different tool catalogs.
Project resources follow the protocol's
[explicit state rules](https://modelcontextprotocol.io/specification/2026-07-28/basic#statelessness).
Substitute the workspace ID in these templates.

- `klein://workspaces/{workspace_id}/project/summary`
- `klein://workspaces/{workspace_id}/profiles/installed`
- `klein://workspaces/{workspace_id}/slices/{id}/layers/{layer}`

Resources have private, zero-TTL caching hints. An unknown resource or
expired workspace URI returns `-32602`. The optional prompts are `design`
and `review_slice`. The same information is accessible via tools.

- [Server.cpp](../src/mcp/Server.cpp) uses the pinned
  [cxxmcp 1.3.0 protocol library](https://github.com/caomengxuan666/cxxmcp/tree/v1.3.0).
  The application owns the stdio loop to support direct requests,
  validate metadata on every method and set private cache hints. The
  protocol and application share the distribution's JSON headers with
  `KLEIN_USE_SYSTEM_DEPS=ON` and use separate copies by default. Only
  serialized payloads cross [Connection.hpp](../src/mcp/Connection.hpp).
  [Connection.cpp](../src/mcp/Connection.cpp) routes explicit handles to
  independent private histories or approved per-window sockets.
- [Catalog.cpp](../src/mcp/Catalog.cpp) defines schemas and validates
  tool inputs on the document owner's side. [Commands.cpp](../src/mcp/Commands.cpp)
  implements the operations. [Session.cpp](../src/mcp/Session.cpp) owns
  drafts, jobs and handles. [Render.cpp](../src/mcp/Render.cpp) implements
  CPU mesh rendering and Cairo path views.
- [Controller.cpp](../src/application/Controller.cpp) shares edit checks,
  plate and layer actions, invalidation, history publication, picking and
  calibration with GTK. A shared `SlicePlan` validates the complete batch
  before publishing results for either caller.
  [Sharing.cpp](../src/gnome/Sharing.cpp) runs expensive operations on
  snapshots and publishes changes on the GTK main context. Project and
  model handles are workspace-local and leave native 3MF v3 unchanged.
- [PrinterTools.cpp](../src/gnome/PrinterTools.cpp) translates typed
  reports into an allowlisted response. [PrinterCoordinator.cpp](../src/gnome/PrinterCoordinator.cpp)
  manages the window's native service, selection, watch and cancellation.
  Only GTK submits approved commands. Printer callbacks run on the window
  context. The stdio executable has no LAN transport.
- Requests are capped at 1 MiB and 32 nesting levels with 16 pending
  document calls and four request workers. The local bridge limits
  responses to 16 MiB. Drafts support up to 256 plates, 4,096 parts and ten million triangles.
  Request smaller images or isolate a model if rasterization exceeds
  its work limit. Image dimensions range from 128 to 1,536 pixels.

### Choosing the C++ library

The selection came from local Linux probes of the pinned SDKs. The
cxxmcp protocol target worked with C++17 and could be linked without its
client, server or HTTP stack. The stock example accepted missing request
metadata on some paths and returned public caching hints for a resource.
The stdio adapter handles both policies explicitly.

The [other C++17 candidate](https://github.com/jesspig/modelcontextprotocol-cpp-sdk/releases/tag/0.3.13)
required CMake 3.28 and additional submodules. Its stock EchoServer
rejected direct calls before initialization and stayed alive beyond the
five-second shutdown check in the setup tested. These observations refer
to those builds. Recheck direct calls, metadata errors, cache privacy and
EOF when updating the dependency. The official Python MCP client and
Codex also worked as independent clients of the final stdio server.
These interoperability checks cover a subset of the protocol.

## Verify without hardware

Run from the repository root with the usual [test dependencies](gnome.md#validation).
The installed engine is used for slicing. The UI test executable uses
the injected [in-memory printer](../tests/MockPrinter.cpp). The separate
transport suite, `gnome-lan-print`, uses loopback only. Never use a real
printer for this suite. `mcp-stdio` and `gnome-mcp-ipc` need no engine or
display. `mcp-project` is skipped without the engine and profiles.

```sh
ctest --preset gnome -R '^(mcp-|gnome-mcp-ipc$)'
SLICER_SCREENSHOTS=build-gnome/screenshots bash scripts/test-gnome-wayland.sh build-gnome '^(gnome-|mcp-)'
WIDTH=480 HEIGHT=670 SLICER_SCREENSHOTS=build-gnome/compact bash scripts/test-gnome-wayland.sh build-gnome '^gnome-(design|locale|mcp|mcp-print)$'
```

Check for skipped tests. [McpTests.py](../tests/McpTests.py) exercises
the protocol, two concurrent private projects, two simulated desktop
connections, cancellation, all edit operations, the reference tag, file
boundaries and atomic slice publication. [McpWindow.hpp](../tests/McpWindow.hpp)
checks the registered action inventory, grants, concurrent desktop edits,
search cancellation, review revocation, exact simulated G-code bytes,
one-use start permissions, uncertain transfers and stale jobs. It also checks
that status polling preserves a user-opened video stream and that peripheral
actions are rejected.
