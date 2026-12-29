// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "Slicing.hpp"
#include "AtomicFile.hpp"
#include "Geometry.hpp"
#include "Process.hpp"
#include <gio/gio.h>
#include <glib/gi18n.h>
#include <archive.h>
#include <archive_entry.h>
#include <array>
#include <string_view>
#include <nlohmann/json.hpp>
#include <cerrno>
#include <charconv>
#include <cstring>
#include <iomanip>
#include <limits>
#include <optional>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <sys/wait.h>
#include <unistd.h>

namespace SlicerKlein::App {
// The read-only mapping outlives the job directory without keeping a second
// complete in-memory copy of the compressed print job.
struct SlicedPackage
{
    std::unique_ptr<GMappedFile, decltype(&g_mapped_file_unref)> map;
    explicit SlicedPackage(const fs::path& path) : map(g_mapped_file_new(path.c_str(), false, nullptr), g_mapped_file_unref) {}
    std::string_view bytes() const { return {g_mapped_file_get_contents(map.get()), g_mapped_file_get_length(map.get())}; }
};
namespace {
void write_output(const fs::path& path, std::string_view bytes)
{
    g_autoptr(GError) error = nullptr;
    if (!g_file_set_contents_full(path.c_str(), bytes.data(), bytes.size(),
                                  GFileSetContentsFlags(G_FILE_SET_CONTENTS_CONSISTENT | G_FILE_SET_CONTENTS_DURABLE), 0644, &error))
        throw std::runtime_error(error->message);
}

bool contains_gcode(std::string_view package, std::string_view gcode)
{
    std::unique_ptr<archive, decltype(&archive_read_free)> reader(archive_read_new(), archive_read_free);
    auto                                                   a = reader.get();
    archive_read_support_format_zip(a);
    if (archive_read_open_memory(a, package.data(), package.size()) != ARCHIVE_OK)
        return false;
    archive_entry* entry;
    bool           found = false;
    int            status;
    while ((status = archive_read_next_header(a, &entry)) == ARCHIVE_OK) {
        if (g_strcmp0(archive_entry_pathname(entry), "Metadata/plate_1.gcode") != 0)
            continue;
        if (found || archive_entry_size(entry) != static_cast<la_int64_t>(gcode.size()))
            return false;
        std::array<char, 65536> chunk;
        while (!gcode.empty()) {
            auto n = archive_read_data(a, chunk.data(), chunk.size());
            if (n <= 0 || gcode.substr(0, n) != std::string_view(chunk.data(), n))
                return false;
            gcode.remove_prefix(n);
        }
        if (archive_read_data(a, chunk.data(), chunk.size()) != 0)
            return false;
        found = true;
    }
    return found && status == ARCHIVE_EOF;
}

struct Directory
{
    fs::path path;
    Directory()
    {
        auto dir = g_dir_make_tmp("slicer-klein-XXXXXX", nullptr);
        if (!dir)
            throw std::runtime_error("Cannot create the slicing directory.");
        path = dir;
        g_free(dir);
    }
    ~Directory()
    {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};
void check(const std::atomic_bool& cancel)
{
    if (cancel.load())
        throw std::runtime_error("Slicing cancelled.");
}

std::optional<std::string> run(const std::vector<std::string>&              args,
                               const fs::path&                              dir,
                               const std::atomic_bool&                      cancel,
                               const std::function<void(int, std::string)>& progress)
{
    std::vector<const char*> argv;
    for (auto& s : args)
        argv.push_back(s.c_str());
    argv.push_back(nullptr);
    g_autoptr(GSubprocessLauncher) launcher = system_launcher(G_SUBPROCESS_FLAGS_NONE);
    g_subprocess_launcher_set_cwd(launcher, dir.c_str());
    g_subprocess_launcher_setenv(launcher, "TMPDIR", dir.c_str(), true);
    g_subprocess_launcher_set_stdout_file_path(launcher, (dir / "stdout").c_str());
    g_subprocess_launcher_set_stderr_file_path(launcher, (dir / "stderr").c_str());
    g_autoptr(GError) error      = nullptr;
    g_autoptr(GSubprocess) child = g_subprocess_launcher_spawnv(launcher, argv.data(), &error);
    if (!child)
        throw std::runtime_error(error->message);
    const auto started = g_get_monotonic_time();
    g_debug("Engine %s started in %s", g_subprocess_get_identifier(child), dir.c_str());
    // Synchronous work stays on the job thread, including child termination and reaping.
    g_autoptr(GMainContext) context = g_main_context_new();
    g_main_context_push_thread_default(context);
    bool done = false;
    g_subprocess_wait_async(
        child, nullptr,
        [](GObject* object, GAsyncResult* result, gpointer data) {
            g_subprocess_wait_finish(G_SUBPROCESS(object), result, nullptr);
            *static_cast<bool*>(data) = true;
        },
        &done);
    std::ifstream  log(dir / "stdout", std::ios::binary);
    std::streamoff offset  = 0;
    int            percent = 0;
    while (!done) {
        if (cancel.load())
            g_subprocess_force_exit(child);
        g_main_context_iteration(context, false);
        if (progress) {
            // libc++ keeps the underlying file at EOF after clear(). Resume
            // after the last complete line and drain once after the child exits.
            log.clear();
            log.seekg(offset);
            std::string line;
            while (std::getline(log, line)) {
                if (log.eof() && !done)
                    break;
                offset += line.size() + 1;
                auto i = line.find("default_status_callback: percent=");
                auto j = line.find(", message=");
                if (i == line.npos || j == line.npos)
                    continue;
                int value = std::atoi(line.c_str() + i + std::strlen("default_status_callback: percent="));
                if (value <= percent || value > 100)
                    continue;
                percent = value;
                progress(percent, line.substr(j + 10, line.find(", message_type=", j) - j - 10));
            }
        }
        if (!done)
            g_usleep(30000);
    }
    g_main_context_pop_thread_default(context);
    const bool crashed = g_subprocess_get_if_signaled(child);
    g_debug("Engine finished after %.1f s with %s %d%s", (g_get_monotonic_time() - started) / 1e6, crashed ? "signal" : "exit status",
            crashed ? g_subprocess_get_term_sig(child) : g_subprocess_get_exit_status(child), cancel.load() ? " (cancelled)" : "");
    check(cancel);
    auto file = dir / "result.json";
#ifdef KLEIN_OPTIONAL_SLICE_REPORT
    // Anycubic compiles the JSON report writer only on Linux. Only a
    // genuinely absent report allows the stricter package check below.
    if (g_subprocess_get_successful(child) && fs::symlink_status(file).type() == fs::file_type::not_found)
        return std::nullopt;
#endif
    auto report = nlohmann::json::parse(std::ifstream(file), nullptr, false);
    if (!g_subprocess_get_successful(child) || !report.is_object() || report.value("return_code", -1) != 0) {
        if (report.is_object() && report.value("return_code", 0) != 0)
            throw std::runtime_error(report.value("error_string", "Slicing failed."));
        std::ifstream log(dir / "stderr");
        std::string   line, last;
        while (std::getline(log, line))
            if (!line.empty())
                last = line;
        // Distinguish an engine crash from a rejected job. A crash often leaves no message.
        if (crashed)
            throw std::runtime_error(_("The slicing engine stopped unexpectedly. Try again or check its installation.") +
                                     std::string(" (") + g_strsignal(g_subprocess_get_term_sig(child)) + ")");
        throw std::runtime_error("Slicing failed. " + last.substr(0, 320));
    }
    const auto& plates = report.at("sliced_plates");
    if (!plates.is_array() || plates.empty())
        throw std::runtime_error("Invalid slicing report.");
    std::string warning;
    for (const auto& info : plates)
        warning += info.at("warning_message").get<std::string>();
    return warning;
}

// Each field ends at a comment, a line break or the terminating NUL of
// result.gcode. Reject leading whitespace so strtod cannot enter another line.
std::from_chars_result gcode_float(const char* first, const char* last, float& value)
{
#ifdef KLEIN_USE_ASCII_STRTOD
    if (first == last || *first == '+' || g_ascii_isspace(*first))
        return {first, std::errc::invalid_argument};
    // In a move like Y0X10 the X starts a new axis. strtod accepts hex.
    auto digits = first + (*first == '-');
    if (last - digits >= 2 && digits[0] == '0' && (digits[1] == 'X' || digits[1] == 'x')) {
        value = 0;
        return {digits + 1, {}};
    }
    char* end   = nullptr;
    errno       = 0;
    auto parsed = g_ascii_strtod(first, &end);
    if (end == first || end > last)
        return {first, std::errc::invalid_argument};
    if (errno == ERANGE || !std::isfinite(parsed) || std::abs(parsed) > std::numeric_limits<float>::max() ||
        (parsed != 0 && float(parsed) == 0))
        return {end, std::errc::result_out_of_range};
    value = float(parsed);
    return {end, {}};
#else
    return std::from_chars(first, last, value);
#endif
}

Feature classify(std::string_view type)
{
    if (type.find("Support") != type.npos)
        return Feature::Support;
    if (type.find("wall") != type.npos)
        return Feature::Wall;
    if (type.find("infill") != type.npos)
        return Feature::Infill;
    if (type.find("surface") != type.npos)
        return Feature::Surface;
    return Feature::Other;
}
} // namespace

Result parse_gcode(std::string text, const std::atomic_bool& cancel)
{
    Result result;
    result.gcode = std::move(text);
    std::string_view rest(result.gcode);
    Vec              xyz      = Vec::Zero();
    bool             relative = false, relative_e = false, known = false;
    float            extruder = 0, speed = 0, temperature = 0, fan = 0;
    unsigned         slot   = 1;
    bool             wiping = false, seam = false, tower = false, flushing = false;
    const bool       infer = rest.find(";Z:") == rest.npos;
    auto             event = [&](Event type, Vec a, Vec b) {
        if (result.events.size() >= 4000000)
            throw std::runtime_error("Too many travel moves.");
        result.events.push_back({a, b, type, result.paths.size(), result.layers.size()});
    };
    Feature feature = Feature::Other;
    float   width = 0.4f, thickness = 0.2f;
    while (!rest.empty()) {
        check(cancel);
        auto offset  = unsigned(result.gcode.size() - rest.size());
        auto newline = rest.find('\n');
        auto line    = rest.substr(0, newline);
        rest.remove_prefix(newline == rest.npos ? rest.size() : newline + 1);
        if (!line.empty() && line.back() == '\r')
            line.remove_suffix(1);
        auto starts = [&](std::string_view key) { return line.substr(0, key.size()) == key; };
        auto read   = [&](std::string_view prefix, std::string& value) {
            if (starts(prefix))
                value = line.substr(prefix.size());
        };
        read("; estimated printing time (normal mode) = ", result.duration);
        read("; total filament used [g] = ", result.grams);
        read("; printer_settings_id = ", result.machine);
        read("; total filament cost = ", result.cost);
        read("; total filament change = ", result.changes);
        read("; filament used [g] = ", result.weights);
        if (starts(";WIPE_START"))
            wiping = true;
        if (starts(";WIPE_END"))
            wiping = false;
        if (starts("; FLUSH_START"))
            flushing = true;
        if (starts("; FLUSH_END"))
            flushing = false;
        if (starts(";TYPE:")) {
            tower = starts(";TYPE:Prime tower");
            seam  = starts(";TYPE:Outer wall");
        }
        if (starts(";TYPE:"))
            feature = classify(line.substr(6));
        auto dimension = [&](std::string_view prefix, float& value) {
            if (!starts(prefix))
                return;
            float parsed = 0;
            auto  status = gcode_float(line.data() + prefix.size(), line.data() + line.size(), parsed);
            if (status.ec == std::errc{} && parsed > 0 && parsed < 10)
                value = parsed;
        };
        dimension(";WIDTH:", width);
        dimension(";HEIGHT:", thickness);
        if (starts(";Z:")) {
            float height = 0;
            auto  parsed = gcode_float(line.data() + 3, line.data() + line.size(), height);
            if (result.layers.size() > 100000)
                throw std::runtime_error("Too many G-code layers.");
            if (parsed.ec == std::errc{} && std::isfinite(height))
                result.layers.push_back({height, result.paths.size()});
        }
        line     = line.substr(0, line.find(';'));
        auto pos = line.find_first_not_of(" \t");
        if (pos == line.npos)
            continue;
        line.remove_prefix(pos);
        auto command = line.substr(0, line.find_first_of(" \t"));
        if (command == "G90")
            relative = false;
        if (command == "G91")
            relative = true;
        if (command == "M82")
            relative_e = false;
        if (command == "M83")
            relative_e = true;
        if (command[0] == 'T') {
            unsigned tool   = 0;
            auto     parsed = std::from_chars(command.data() + 1, command.data() + command.size(), tool);
            if (parsed.ec == std::errc{} && tool < 256)
                slot = tool + 1;
        }
        if (command == "G9111") {
            auto key = line.find("extruderTemp=");
            if (key != line.npos) {
                float v = 0;
                if (gcode_float(line.data() + key + 13, line.data() + line.size(), v).ec == std::errc{} && std::isfinite(v))
                    temperature = v;
            }
        }
        if (command == "M107")
            fan = 0;
        if (command == "M104" || command == "M109" || command == "M106") {
            auto s = line.find('S');
            if (s == line.npos) {
                if (command == "M106")
                    fan = 100;
                continue;
            }
            float v = 0;
            if (gcode_float(line.data() + s + 1, line.data() + line.size(), v).ec == std::errc{} && std::isfinite(v)) {
                if (command == "M106")
                    fan = std::clamp(v * 100 / 255, 0.f, 100.f);
                else
                    temperature = v;
            }
        }
        const bool reset = command == "G92";
        if (!reset && command != "G0" && command != "G1" && command != "G2" && command != "G3")
            continue;
        Vec   target = xyz;
        float e = 0, dx = 0, dy = 0;
        bool  xy     = false;
        auto  cursor = line.data() + command.size(), end = line.data() + line.size();
        while (cursor < end) {
            char key = *cursor++;
            if (key == ' ' || key == '\t')
                continue;
            float v      = 0;
            auto  parsed = gcode_float(cursor, end, v);
            if (parsed.ec != std::errc{} || !std::isfinite(v))
                continue;
            cursor = parsed.ptr;
            if (key == 'F' && v > 0)
                speed = v / 60;
            if (key == 'E') {
                e        = relative_e ? v : v - extruder;
                extruder = reset || !relative_e ? v : extruder + v;
            }
            if (key == 'I')
                dx = v;
            if (key == 'J')
                dy = v;
            if (key >= 'X' && key <= 'Z') {
                const int index = key - 'X';
                target[index]   = (relative && !reset ? xyz[index] : 0) + v;
                xy |= index != 2;
            }
        }
        if (!reset && infer && e > 0 && known && xy && (result.layers.empty() || std::abs(result.layers.back().z - target.z()) > .0001f)) {
            if (result.layers.size() >= 100000)
                throw std::runtime_error("Too many layers.");
            result.layers.push_back({target.z(), result.paths.size()});
        }
        if (!reset && known && !result.layers.empty()) {
            if (wiping)
                event(Event::Wipe, xyz, target);
            else if (e < 0)
                event(Event::Retract, xyz, target);
            else if (e > 0 && !xy)
                event(Event::Prime, xyz, target);
            else if (e == 0 && xy)
                event(Event::Travel, xyz, target);
        }
        if (!reset && !result.layers.empty() && e > 0 && known && xy) {
            if (std::isfinite(e) && e < 1000000)
                result.filament_mm[slot][flushing ? 3 : tower ? 2 : feature == Feature::Support ? 1 : 0] += e;
            if (seam) {
                event(Event::Seam, xyz, xyz);
                seam = false;
            }
            Vec  from = xyz;
            auto add  = [&](Vec to) {
                if (result.paths.size() >= 12000000)
                    throw std::runtime_error("The toolpath preview exceeds its memory limit.");
                if (!to.allFinite() || !from.allFinite() || to.cwiseAbs().maxCoeff() > 1e6f || from.cwiseAbs().maxCoeff() > 1e6f)
                    throw std::runtime_error("Invalid G-code coordinates.");
                if ((to - from).head<2>().squaredNorm() > 1e-12f) {
                    result.extent.extend(from);
                    result.extent.extend(to);
                    if (speed > 0) {
                        double seconds = (to - from).norm() / speed;
                        result.layers.back().seconds += seconds;
                        result.seconds[int(feature)] += seconds;
                    }
                    result.paths.push_back({from, to, feature, width, thickness, speed, temperature, fan, slot, offset});
                }
                from = to;
            };
            if ((command == "G2" || command == "G3") && (dx != 0 || dy != 0)) {
                Vec   center = from + Vec(dx, dy, 0);
                float r = std::hypot(dx, dy), start = std::atan2(-dy, -dx);
                float angle = std::atan2(target.y() - center.y(), target.x() - center.x()) - start;
                if (command == "G2" && angle >= 0)
                    angle -= 2 * M_PI;
                if (command == "G3" && angle <= 0)
                    angle += 2 * M_PI;
                int steps = int(std::clamp(std::abs(angle) * r * 2, 2.f, 512.f));
                for (int i = 1; i < steps; ++i) {
                    float t = start + angle * i / steps;
                    add(center + Vec(r * std::cos(t), r * std::sin(t), 0));
                }
            }
            add(target);
            result.layers.back().end = result.paths.size();
        }
        xyz = target;
        known |= xy;
    }
    if (result.paths.empty())
        throw std::runtime_error("No printable layers were found in the G-code.");
    for (auto s : {&result.machine, &result.grams, &result.duration, &result.cost, &result.weights, &result.changes})
        if (!g_utf8_validate(s->data(), s->size(), nullptr) || s->size() > 512)
            s->clear();
    return result;
}

std::string export_stem(const Project& p, const std::string& project_name, const std::string& pattern)
{
    auto&       plate  = p.plate();
    Properties  fields = {{"project", project_name},
                          {"plate", plate.name},
                          {"number", std::to_string(p.active + 1)},
                          {"printer", p.machine},
                          {"filament", p.filament.substr(0, p.filament.find(" @"))},
                          {"process", p.process.substr(0, p.process.find(" @"))}};
    std::string result;
    for (size_t i = 0; i < pattern.size();) {
        auto c = pattern[i++];
        if (c == '{') {
            auto end = pattern.find('}', i);
            auto key = pattern.substr(i, end - i);
            if (end == pattern.npos || !fields.count(key))
                throw std::runtime_error("Unknown file name field.");
            result += fields.at(key);
            i = end + 1;
        } else if (c == '}' || c == '/' || c == '\\')
            throw std::runtime_error("Use a file name without folder separators.");
        else
            result += c;
    }
    for (char& c : result)
        if (c == '/' || c == '\\' || static_cast<unsigned char>(c) < 32)
            c = '-';
    if (result.empty() || result[0] == '.' || result.size() > 200)
        throw std::runtime_error("Choose a shorter, visible file name.");
    return result;
}

Result post_process(const Result& original, const fs::path& program, std::chrono::milliseconds timeout)
{
    if (!program.is_absolute() || !fs::is_regular_file(program) || !g_file_test(program.c_str(), G_FILE_TEST_IS_EXECUTABLE))
        throw std::runtime_error("Choose an executable program.");
    Directory temp;
    auto      file = temp.path / "print.gcode";
    export_gcode(file, original);
    // Keep the entire script process group under the same deadline, including
    // any tools it starts. Only async-signal-safe calls are allowed after fork.
    auto group = [](gpointer) {
        if (setpgid(0, 0) != 0)
            _exit(126);
    };
    auto  flags   = GSpawnFlags(G_SPAWN_DO_NOT_REAP_CHILD | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL);
    auto  command = program.string(), argument = file.string();
    char* argv[]            = {command.data(), argument.data(), nullptr};
    g_autoptr(GError) error = nullptr;
    g_auto(GStrv) env       = system_environment();
    GPid pid;
    if (!g_spawn_async(temp.path.c_str(), argv, env, flags, group, nullptr, &pid, &error))
        throw std::runtime_error(error->message);
    auto deadline = std::chrono::steady_clock::now() + timeout;
    int  status;
    for (;;) {
        auto result = waitpid(pid, &status, WNOHANG);
        if (result == pid)
            break;
        if (result < 0 && errno != EINTR)
            throw std::system_error(errno, std::generic_category());
        if (std::chrono::steady_clock::now() >= deadline) {
            kill(-pid, SIGTERM);
            // Leave the leader unreaped until after SIGKILL so its process
            // group ID cannot be reused during the grace period.
            g_usleep(5 * G_TIME_SPAN_SECOND);
            kill(-pid, SIGKILL);
            while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
            throw std::runtime_error(_("The post-processing program timed out."));
        }
        g_usleep(20000);
    }
    if (!g_spawn_check_wait_status(status, &error))
        throw std::runtime_error(error->message);
    if (!fs::is_regular_file(fs::symlink_status(file)))
        throw std::runtime_error("The program did not leave a G-code file.");
    return read_gcode(file, false);
}
void export_paths(const fs::path& path, const Result& result)
{
    AtomicFile    file(path);
    std::ofstream out(file.path());
    out.exceptions(std::ios::failbit | std::ios::badbit);
    out.imbue(std::locale::classic());
    out << std::setprecision(9);
    for (auto& p : result.paths) {
        out << "v " << p.start.transpose() << "\nv " << p.end.transpose() << "\nl -2 -1\n";
    }
    out.close();
    file.commit();
}
std::vector<unsigned> package_plates(const fs::path& path)
{
    std::unique_ptr<archive, decltype(&archive_read_free)> reader(archive_read_new(), archive_read_free);
    archive_read_support_format_zip(reader.get());
    if (archive_read_open_filename(reader.get(), path.c_str(), 65536) != ARCHIVE_OK)
        throw std::runtime_error("Cannot open sliced 3MF.");
    std::set<unsigned> ids;
    archive_entry*     entry;
    int                status;
    while ((status = archive_read_next_header(reader.get(), &entry)) == ARCHIVE_OK) {
        if (!archive_entry_pathname(entry))
            continue;
        std::string                name   = archive_entry_pathname(entry);
        constexpr std::string_view prefix = "Metadata/plate_";
        if (name.rfind(prefix, 0) != 0)
            continue;
        unsigned id    = 0;
        auto     token = std::from_chars(name.data() + prefix.size(), name.data() + name.size(), id);
        if (token.ec == std::errc{} && id && id <= 256 && name == "Metadata/plate_" + std::to_string(id) + ".gcode" &&
            !ids.insert(id).second)
            throw std::runtime_error("Duplicate plate in sliced 3MF.");
    }
    if (status != ARCHIVE_EOF || ids.empty())
        throw std::runtime_error("No embedded G-code found. Use Open for editable projects.");
    return {ids.begin(), ids.end()};
}
Result read_package(const fs::path& path, unsigned plate, const std::atomic_bool& cancel)
{
    std::unique_ptr<archive, decltype(&archive_read_free)> a(archive_read_new(), archive_read_free);
    archive_read_support_format_zip(a.get());
    if (archive_read_open_filename(a.get(), path.c_str(), 65536) != ARCHIVE_OK)
        throw std::runtime_error("Cannot open sliced 3MF.");
    auto           name = "Metadata/plate_" + std::to_string(plate) + ".gcode";
    archive_entry* entry;
    while (archive_read_next_header(a.get(), &entry) == ARCHIVE_OK) {
        check(cancel);
        if (!archive_entry_pathname(entry) || name != archive_entry_pathname(entry))
            continue;
        auto size = archive_entry_size(entry);
        if (size <= 0 || size > 512 * 1024 * 1024)
            throw std::runtime_error("Invalid G-code entry size.");
        std::string bytes(size, '\0');
        if (archive_read_data(a.get(), bytes.data(), size) != size)
            throw std::runtime_error("Incomplete G-code entry.");
        return parse_gcode(std::move(bytes), cancel);
    }
    throw std::runtime_error("There is no embedded G-code for this plate.");
}

Result read_gcode(const fs::path& path, const std::atomic_bool& cancel)
{
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in || in.tellg() <= 0)
        throw std::runtime_error("Missing or empty G-code file.");
    if (in.tellg() > 512 * 1024 * 1024)
        throw std::runtime_error("G-code is too large to preview.");
    std::string text(in.tellg(), '\0');
    in.seekg(0);
    if (!in.read(text.data(), text.size()))
        throw std::runtime_error("Incomplete G-code.");
    return parse_gcode(std::move(text), cancel);
}

void export_gcode(const fs::path& path, const Result& result)
{
    if (result.gcode.empty() || result.paths.empty())
        throw std::runtime_error("Slice the plate before exporting.");
    write_output(path, result.gcode);
}

void export_package(const fs::path& path, const Result& result)
{
    if (!result.package || !contains_gcode(result.package->bytes(), result.gcode))
        throw std::runtime_error(_("The sliced 3MF does not contain the previewed G-code."));
    write_output(path, result.package->bytes());
}

Result slice(const Profiles&                       profiles,
             const Project&                        snapshot,
             const fs::path&                       engine,
             const std::atomic_bool&               cancel,
             std::function<void(int, std::string)> progress)
{
    check(cancel);
    auto& plate = snapshot.plate();
    if (plate.parts.empty())
        throw std::runtime_error("Add a model to the plate before slicing.");
    auto issue = plate.issue(profiles.machine(snapshot).bed);
    if (!issue.empty())
        throw std::runtime_error(issue);
    Directory job;
    profiles.prepare(snapshot, job.path);
    std::vector<std::string> args{engine.string(),
                                  "--datadir",
                                  "data",
                                  "--outputdir",
                                  ".",
                                  "--orient",
                                  "0",
                                  "--arrange",
                                  "0",
                                  "--slice",
                                  "1",
                                  "--export-3mf",
                                  "job.3mf",
                                  "--load-settings",
                                  "machine.json;process.json",
                                  "--load-filaments",
                                  "filament.json"};
    const auto               slots = profiles.slot_count(snapshot);
    // With a project, --load-filaments maps all materials to slot 1 and disables the prime tower.
    if (slots > 1)
        args.resize(args.size() - 2);
    if (slots > 1)
        args.push_back("--allow-multicolor-oneplate");
    fs::create_directory(job.path / "data");
    if (!plate.changes.empty() || !plate.custom.empty()) {
        bool tool_change = std::any_of(plate.changes.begin(), plate.changes.end(), [](auto& item) { return item.second != 0; });
        if (tool_change && std::any_of(plate.parts.begin(), plate.parts.end(), [](auto& part) {
                if (!part.printable)
                    return false;
                return part.slot != 1 || std::any_of(part.volumes.begin(), part.volumes.end(), [](auto& v) { return v.slot > 1; }) ||
                       std::any_of(part.facets.begin(), part.facets.end(), [](auto& entry) { return entry.second[0] > 1; });
            }))
            throw std::runtime_error(
                "Layer tool changes require a single starting filament in slot 1. Use filament order for multicolor geometry.");
        nlohmann::json changes = {{"mode", tool_change ? "MultiAsSingle" : "SingleExtruder"}, {"gcodes", nlohmann::json::array()}};
        for (auto& [z, id] : plate.changes)
            changes["gcodes"].push_back({{"print_z", z},
                                         {"type", id ? "ToolChange" : "PausePrint"},
                                         {"color", id ? slot_color(snapshot, id) : ""},
                                         {"extruder", id ? id : 1},
                                         {"extra", ""}});
        for (auto& [z, code] : plate.custom)
            changes["gcodes"].push_back({{"print_z", z}, {"type", "Custom"}, {"color", ""}, {"extruder", 1}, {"extra", code}});
        auto& actions = changes["gcodes"];
        std::sort(actions.begin(), actions.end(), [](auto& a, auto& b) { return a.at("print_z") < b.at("print_z"); });
        std::ofstream output(job.path / "changes.json");
        output.exceptions(std::ios::failbit | std::ios::badbit);
        output << changes;
        output.close();
        args.insert(args.end(), {"--load-custom-gcodes", "changes.json"});
    }
    auto input   = snapshot;
    input.plates = {plate};
    input.active = 0;
    auto& parts  = input.plate().parts;
    parts.erase(std::remove_if(parts.begin(), parts.end(), [](auto& p) { return !p.printable; }), parts.end());
    bool scoped   = slots > 1 || !snapshot.colors.empty() || plate.bed_type != "Textured PEI Plate" || !plate.changes.empty();
    auto supports = [&](const Properties& settings, bool fallback) {
        auto it = settings.find("enable_support");
        return it == settings.end() ? fallback : it->second == "1";
    };
    bool plate_supports = supports(plate.overrides, profiles.value(snapshot, "enable_support") == "1");
    for (auto& part : parts) {
        scoped |= part.position.z() > 0 || !part.volumes.empty() || !part.overrides.empty() || !part.curve.empty() ||
                  !part.ranges.empty() || !part.facets.empty();
        if (part.position.z() == 0 && !part.volumes.empty() && !supports(part.overrides, plate_supports) &&
            std::none_of(part.volumes.begin(), part.volumes.end(), [&](auto& v) { return supports(v.overrides, false); })) {
            check(cancel);
            check_assembly_support(part);
        }
    }
    if (scoped) {
        save_project(job.path / "input.3mf", input, ProjectFormat::Presets, &profiles);
        args.push_back("input.3mf");
    } else {
        size_t index = 0;
        for (auto& part : parts) {
            check(cancel);
            auto name = "part-" + std::to_string(++index) + ".stl";
            write_stl(job.path / name, part, &cancel);
            args.push_back(name);
        }
    }
    check(cancel);
    if (progress)
        args.insert(args.begin() + 1, {"--debug", "4"});
    auto warning = run(args, job.path, cancel, progress);
    if (progress)
        progress(100, "Reading toolpaths");
    auto result  = read_gcode(job.path / "plate_1.gcode", cancel);
    auto package = std::make_shared<SlicedPackage>(job.path / "job.3mf");
    if (package->map)
        result.package = std::move(package);
    auto& text    = result.gcode;
    auto  matches = [&](const std::string& key, const std::string& value) {
        const std::string field = "\n; " + key + " = " + value;
        return text.find(field + "\n") != text.npos || text.find(field + "\r\n") != text.npos;
    };
    std::string materials;
    for (unsigned i = 0; i < slots; ++i) {
        if (i)
            materials += ";";
        materials += "\"" + snapshot.material(i + 1) + "\"";
    }
    if (!matches("printer_settings_id", snapshot.machine) || !matches("nozzle_diameter", profiles.machine(snapshot).nozzle) ||
        !matches("print_settings_id", snapshot.process) || !matches("filament_settings_id", materials))
        throw std::runtime_error("The engine output does not match the selected printer, nozzle, material or print profile.");
    if (warning)
        result.warning = std::move(*warning);
    else {
        if (!result.package || !contains_gcode(result.package->bytes(), result.gcode))
            throw std::runtime_error(_("The sliced 3MF does not contain the previewed G-code."));
        // A nonempty warning also prevents an unattended start.
        result.warning = _("The slicing engine did not provide a warning report. Review the preview before printing.");
    }
    return result;
}
} // namespace SlicerKlein::App
