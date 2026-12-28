#include "LanClient.hpp"
#include <filesystem>
#include <glib/gi18n.h>
#include <memory>
#include <stdexcept>

namespace SlicerKlein::Gnome::Lan {
namespace {
GSubprocess* launch()
{
    auto        path   = std::filesystem::read_symlink("/proc/self/exe").parent_path() / "slicer-klein-lan.py";
    const char* python = g_getenv("ANYCUBIC_LAN_PYTHON");
#ifdef GNOME_LAN_PYTHON
    if (!python && g_file_test(GNOME_LAN_PYTHON, G_FILE_TEST_IS_EXECUTABLE))
        python = GNOME_LAN_PYTHON;
#endif
    auto flags = GSubprocessFlags(G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE);
    auto proc  = g_subprocess_new(flags, nullptr, python ? python : "python3", "-IB", path.c_str(), nullptr);
    if (!proc)
        throw std::runtime_error(_("Could not open the LAN helper. Check the Python installation."));
    return proc;
}

bool send(GSubprocess* proc, const Json& command, std::string_view gcode)
{
    auto line = command.dump() + "\n";
    auto pipe = g_subprocess_get_stdin_pipe(proc);
    bool ok   = g_output_stream_write_all(pipe, line.data(), line.size(), nullptr, nullptr, nullptr) &&
              (gcode.empty() || g_output_stream_write_all(pipe, gcode.data(), gcode.size(), nullptr, nullptr, nullptr));
    return (command.at("op") == "watch" || g_output_stream_close(pipe, nullptr, nullptr)) && ok;
}

std::string message(const Json& reply)
{
    auto reason = reply.value("error", "");
    if (reason == "cloud")
        return _("Turn on LAN Mode on the printer, then check its address again.");
    if (reason == "busy")
        return _("The printer is busy or reports an error. Check its screen before trying again.");
    if (reason == "changed")
        return _("The printer or the active job changed. Check the printer again.");
    if (reason == "filament")
        return _("The filament changed or a slot is empty. Check the spools and choose again.");
    if (reason == "refused")
        return _("Printer error ") + std::to_string(reply.value("code", 0)) + _(". Check the printer screen before sending again.");
    if (reason == "slice")
        return _("The G-code does not match the reviewed setup. Slice the plate again.");
    if (reason == "uncertain")
        return _("No confirmation from the printer. Check the printer screen before trying again. The job may already be running.");
    return _("Cannot reach the printer. Check its address and LAN mode, then try again.");
}

// The dialog owns the connection. In-flight reads and camera controls only
// have weak references, so closing the dialog makes them harmless immediately.
struct Stream : std::enable_shared_from_this<Stream>
{
    GSubprocess*                     process = launch();
    GDataInputStream*                input   = g_data_input_stream_new(g_subprocess_get_stdout_pipe(process));
    GCancellable*                    stop    = g_cancellable_new();
    std::function<void(const Json&)> update;
    std::function<void()>            disconnected;
    ~Stream()
    {
        g_cancellable_cancel(stop);
        g_subprocess_force_exit(process);
        g_object_unref(input);
        g_object_unref(process);
        g_object_unref(stop);
    }
    void read()
    {
        g_data_input_stream_read_line_async(
            input, G_PRIORITY_DEFAULT, stop,
            [](GObject* object, GAsyncResult* r, gpointer data) {
                std::unique_ptr<std::weak_ptr<Stream>> ref(static_cast<std::weak_ptr<Stream>*>(data));
                g_autofree char* line  = g_data_input_stream_read_line_finish(G_DATA_INPUT_STREAM(object), r, nullptr, nullptr);
                auto             state = ref->lock();
                if (!state)
                    return;
                try {
                    if (line) {
                        auto packet = Json::parse(line);
                        if (!packet.contains("error")) {
                            state->update(packet);
                            state->read();
                            return;
                        }
                    }
                } catch (const std::exception&) {}
                state->disconnected();
            },
            new std::weak_ptr<Stream>(weak_from_this()));
    }
};
} // namespace

Json request(const Json& command, std::string_view gcode, std::function<void(int)> progress)
{
    g_autoptr(GSubprocess) proc       = launch();
    bool sent                         = send(proc, command, gcode);
    g_autoptr(GDataInputStream) input = g_data_input_stream_new(g_subprocess_get_stdout_pipe(proc));
    Json result;
    while (true) {
        g_autofree char* line = g_data_input_stream_read_line(input, nullptr, nullptr, nullptr);
        if (!line)
            break;
        auto packet = Json::parse(line, nullptr, false);
        if (progress && packet.contains("transfer"))
            progress(packet.at("transfer").get<int>());
        else
            result = std::move(packet);
    }
    g_subprocess_wait(proc, nullptr, nullptr);
    if (g_subprocess_get_if_exited(proc) && g_subprocess_get_exit_status(proc) == 3)
        throw std::runtime_error(_("LAN printing needs Python 3.13 or newer with anycubic-lan 0.1.3. See README.md for setup."));
    if (!sent || !g_subprocess_get_successful(proc) || !result.is_object())
        throw std::runtime_error(
            message({{"error", command.at("op") == "find" || command.at("op") == "check" ? "unavailable" : "uncertain"}}));
    if (result.contains("error"))
        throw std::runtime_error(message(result));
    return result;
}

void stop_monitor(AdwDialog* owner) { g_object_set_data(G_OBJECT(owner), "lan-stream", nullptr); }

CameraSwitch monitor(AdwDialog* owner, const Json& command, std::function<void(const Json&)> update, std::function<void()> disconnected)
{
    auto state          = std::make_shared<Stream>();
    state->update       = std::move(update);
    state->disconnected = std::move(disconnected);
    if (!send(state->process, command, {}))
        throw std::runtime_error(message({{"error", "unavailable"}}));
    g_signal_connect(owner, "closed", G_CALLBACK(+[](AdwDialog* dialog, gpointer) { stop_monitor(dialog); }), nullptr);
    g_object_set_data_full(G_OBJECT(owner), "lan-stream", new std::shared_ptr<Stream>(state),
                           [](gpointer data) { delete static_cast<std::shared_ptr<Stream>*>(data); });
    state->read();
    return [stream = state->weak_from_this()](bool on) {
        auto current = stream.lock();
        if (!current)
            return false;
        auto        pipe = g_subprocess_get_stdin_pipe(current->process);
        const char* line = on ? "camera\n" : "close\n";
        return bool(g_output_stream_write_all(pipe, line, strlen(line), nullptr, nullptr, nullptr));
    };
}
} // namespace SlicerKlein::Gnome::Lan
