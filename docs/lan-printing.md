# Print over your local network

**Network printing is experimental.** Slicer Klein can print directly to a
Kobra 3, 3 V2, 3 Max, 3 Max V2, 4, S1, S1 Max or X with **LAN Mode**.
For Kobra 1 and 2 models, use **Export G-code**.

You don’t need a cloud account or an Anycubic network plugin. Before sending a
print, Slicer Klein checks that the printer’s model ID and name match the
selected profile. Network printing has been tested on real printers. Results
can vary by model and firmware version, so stay nearby and watch the first prints.

On a Mac, use **Command** instead of **Ctrl** for the shortcuts below.

## Video plugins

On macOS, the app plays H.264 camera video in an FLV stream using the
system decoder. No video plugins are needed.

On Linux, the camera needs GTK with GStreamer support and plugins for FLV
and H.264 video. On Ubuntu, install `gstreamer1.0-plugins-good` and
`gstreamer1.0-plugins-bad` if they’re missing. The AppImage includes the
plugins it needs. It still needs an H.264 decoder, available on Ubuntu in
`gstreamer1.0-libav`. Printing and status updates work without video.

## Send a plate

1. Join the computer and printer to the same trusted private network.
   On the printer, enable **Settings → Network → LAN Mode** and note its IP
   address. This disconnects Anycubic cloud services. See the
   [Kobra 4 LAN guide](https://help.anycubic.com/en/fdm-3d-printer/kobra-4-combo/lan-connection-guide).
2. Choose the physical printer from the selector beside **Slice Plate**
   or **Print…** in the header. Use **Find Printers** to search the LAN
   or **Connect by IP…** to check up to 16 private IPv4 addresses separated
   by spaces. **Cancel** or **Esc** stops a search. Select a result by
   name, model and address. A single compatible IP connects directly.
   Unreachable devices, printers with LAN Mode off and models that don't
   match Print Setup are disabled in the list.
3. In **Preview**, inspect the first layer, supports, custom commands and
   filament changes. Choose **Print…** or **Ctrl+P** to review the selected
   printer. If you need a compatible device, this opens the header selector.
   A busy printer stays in monitoring. Only the current project slice can
   be sent. External jobs and post-processed copies are separate.
4. In **Review Print**, match the physical nozzle, plate and material to the
   settings shown. Confirm each color assignment. For one material you can
   choose the external spool. For multiple colors use separate matching PLA
   spools in the first ACE feeder, up to four. A second feeder's numbering has
   not been verified. TPU uses the external spool. Physically check the
   filament even if the printer reports a matching color.
5. Clear the bed, check the nozzle and spools, then enable the readiness
   switch and select **Start Print**. The printer downloads the previewed
   G-code and can start heating immediately. Stay nearby for the first layer.
   Once the printer confirms the start, progress appears in the workspace.
   If confirmation is lost, **check the printer screen before retrying**.
   There is no automatic retry.

## Monitor a print and use the camera

The header selects one printer per window, even on an empty plate.
Opening the selector shows saved addresses and recent results without
starting a search. Changing the physical printer leaves your project's
print setup and slice intact. The app remembers the last selected address
separately from the configured list and connects only on request.

- In **Prepare** and **Preview**, the header shows the selected printer's
  name and availability. A paused print still counts as **Busy**. Open the
  selector to compare printers, nozzle and bed temperatures, and firmware.
  **Live** identifies the selected connection. Other results show when
  they were checked. Saved addresses have no readings until checked.
  Choose **Find Printers** to search again.
- Select the camera icon at the bottom right to open the live
  view. On a Kobra 4, use the sun icon to switch the light on or off.
  Both icons stay visible even when the feature is unavailable.
- During a print, **Pause** and **Stop Print** appear between the progress
  bar and the camera button. **Pause** changes to **Resume** when the printer
  pauses. Each action asks for confirmation and rechecks the active job.
  Hover over progress to see the file name and current layer when reported.
  **Ctrl+Shift+P** focuses **Pause** or **Resume** during a print. When idle,
  it opens the header selector. After restart it checks the last selected address.
- In **Preview**, check **Live** as soon as the printer starts a print,
  even during warm-up. The slider stays in place until the printer reports
  a valid layer. If readings stop, **Live** waits and resumes automatically.
  Check **Single layer** to see just that layer. The printer model and any
  known layer count must match the preview. Check the file name in the
  progress tooltip to make sure you have the right plate. Moving the slider
  or leaving Preview turns **Live** off. It also stops if the connection
  drops or the print ends or changes.
- Open the bottom-right **Printer Actions** menu for **Print History** or
  **Loaded Spools…**. **Apply Colors** copies selected PLA colors into the
  project. Slice the plate again before printing.
- The camera opens in its own window. Its progress strip shows the
  percentage, remaining time and layer when reported. Select the strip to
  return to the print toolbar. Closing the camera stops video playback.
  Use **F11** to toggle fullscreen and **Esc** to leave it. The viewer keeps
  the camera’s aspect ratio and follows its frame rate automatically.
  Playback starts muted. There are no frame-rate settings to adjust.
- Use the sun button in the video window to toggle **Camera Light**
  when the printer reports a light. Closing the viewer leaves the light
  in its current state.
- If the printer reports no camera, check the camera connection. For an
  unavailable stream, close other viewers and select **Try Again**. If
  no new picture arrives for 15 seconds, **Video Interrupted** replaces
  the frozen image. If playback keeps failing, check the
  [video plugins](#video-plugins). If the printer disconnects, choose
  **Reconnect** in the bottom-right **Printer Actions** menu.

Closing a dialog or the camera keeps monitoring active. Choose **Disconnect**
in **Printer Actions** to close the connection and viewer without
stopping the print. Checking another connection closes the old viewer.
**Print History** lists the last 30 confirmed starts from this computer.
It does not record completion.

## Fix connection problems and check network access

- If discovery fails, try the IP directly. If LAN Mode is off, enable it at
  the printer. Close other LAN clients or camera viewers if they compete for
  the connection.
- If the app asks you to check the spools again, verify the loaded material
  and slot on the printer. Slicer Klein checks the ACE inventory again at
  the start of a print. If the printer reported an external spool sensor,
  that sensor must also respond before printing from the external spool.
- The computer needs access to TCP 18910 and 9883 on the printer, plus
  18088 for video. Discovery uses UDP multicast on port 1900. A print uses
  a single-use HTTP download on a temporary TCP port on the computer. The
  selected printer must be able to connect back. Guest Wi-Fi isolation,
  VPN routing or a firewall can allow status checks while blocking the
  download. Keep the network private and avoid internet port forwarding.
- Use a trusted private network. Discovery, the initial credential exchange,
  G-code and video use local unencrypted connections. MQTT uses TLS with a
  self-signed certificate. The client checks that the printer identity and
  certificate still match the selection before sending a job or control.
  The initial selection cannot authenticate the printer against a trusted CA.
- The client serves up to 512 MiB directly from the reviewed preview in
  memory. The printer can retain the downloaded file. The app saves
  addresses in `printers`, the selected IP in `last-printer` and job metadata
  in `lan-history.json` in the configuration directory. It does not save
  credentials or video there.
