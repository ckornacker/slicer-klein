# LAN printing

This code talks to real printers. A start command heats the printer and moves
it, and the connection can fail at any moment. When something is unclear, the
code refuses and tells the user. The protocol differs between printer models
and firmware versions.

## Rules for commands

- Connect, search and send only when the user asks for it. Nothing runs at
  startup, and a saved address is not permission to contact it.
- Before a print, pause, resume or stop command, `Session::refresh` requests
  new reports. The printer's identity, certificate and state must then match
  what the user reviewed, and for a new print the spools as well. Cached status
  is not enough, because someone may have swapped a spool or started a job at
  the printer.
- Once a command may have reached the printer, any unclear result is
  `Error::Uncertain`. Never send it again automatically. A second start could
  hit a printer that is already running, so the user has to look at it first.
- A print counts as started only when the printer has downloaded the whole file
  and reports an active job with that file name.

## Rules for the network

- Accept private IPv4 addresses only. Take the address from the sender of a
  discovery reply and ignore URLs inside it. Don't follow redirects.
- Video comes only from the selected address on port 18088.
- Addresses, fingerprints, credentials, job names, camera URLs and raw reports
  stay out of logs, project files and replies to MCP clients. Camera URLs can
  contain an access token. Debug messages report state changes only. Dialogs in
  the app may show the user a printer's address and job.

## Threads

- `Service` in `PrinterService.cpp` owns a worker thread with its own GLib
  context. Sessions and parser state live there.
- MQTT callbacks run on another thread and may only add to `Session::Inbox`.
- Results are posted to the main context that created the service. Destroying
  the service drops the ones still queued. `unwatch` drops queued status, light
  and camera updates, but the result of a running `check` or `execute` still
  arrives.
- Read and release a libsoup response on the thread that opened it. The camera
  passes video to GTK through a pipe for this reason.

## Printer models and firmware

- `Models.hpp` maps profile names to the hardware IDs that printers report. Add
  a model only if you know its ID. Slicing and export don't use this table.
- Firmware quirks have a comment where the code handles them, mostly in
  `Protocol.cpp` and `Monitor.cpp`. Document new ones the same way and name the
  model you saw them on.
- The C++ files here contain MIT-licensed code, so they carry a second copyright
  line and `AND MIT` in the license line. Keep both.

## Tests

`gnome-lan` covers parsing and validation. `gnome-lan-print` runs the compiled
client against a simulated printer on this computer and takes about two
minutes. Only its driver, `tests/LanLoopback.cpp`, may accept loopback
addresses. Don't add such an override to the production code.
