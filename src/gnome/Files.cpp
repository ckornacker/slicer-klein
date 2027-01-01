// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "Forms.hpp"
#include "application/Geometry.hpp"
#include <algorithm>
#include <fstream>
#include <unistd.h>
#include <cerrno>
#include <csignal>
#include <charconv>

namespace SlicerKlein::Gnome {
using namespace App;
void Window::path_dialog(
    const char* title, std::string suggestion, std::function<void(fs::path)> callback, bool folder, GCancellable* cancellable)
{
#ifdef __APPLE__
    if (folder) {
        ++choosing;
        mac_panel(window(), title, suggestion, cancellable,
                  [owner = std::weak_ptr<Window*>(lifetime), callback = std::move(callback)](fs::path path) {
                      if (auto alive = owner.lock()) {
                          --(*alive)->choosing;
                          try {
                              if (!path.empty())
                                  callback(std::move(path));
                          } catch (const std::exception& e) {
                              (*alive)->info(_("File Operation Failed"), e.what());
                          }
                      }
                  });
        return;
    }
#endif
    struct Request
    {
        std::weak_ptr<Window*>        owner;
        bool                          folder;
        std::string                   ext;
        std::function<void(fs::path)> done;
    };
    g_autoptr(GtkFileDialog) dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dialog, title);
    auto request = new Request{lifetime, folder, folder ? "" : fs::path(suggestion).extension().string(), std::move(callback)};
    auto finish  = +[](GObject* object, GAsyncResult* r, gpointer data) {
        std::unique_ptr<Request> request(static_cast<Request*>(data));
        auto                     dialog = GTK_FILE_DIALOG(object);
        g_autoptr(GError) error         = nullptr;
        g_autoptr(GFile) file           = request->folder      ? gtk_file_dialog_select_folder_finish(dialog, r, &error) :
                                           request->ext.empty() ? gtk_file_dialog_open_finish(dialog, r, &error) :
                                                                  gtk_file_dialog_save_finish(dialog, r, &error);
        auto alive                      = request->owner.lock();
        if (!alive)
            return;
        auto self = *alive;
        --self->choosing;
        try {
            if (!file) {
                if (error && !g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED) &&
                    !g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_CANCELLED))
                    throw std::runtime_error(error->message);
                return;
            }
            g_autofree char* path = g_file_get_path(file);
            if (!path)
                throw std::runtime_error(request->folder ? _("Choose a local folder.") : _("Select a local file."));
            if (!request->ext.empty() && g_ascii_strcasecmp(fs::path(path).extension().c_str(), request->ext.c_str()))
                throw std::runtime_error(_("Use the file extension ") + request->ext);
            if (!request->ext.empty() && !self->file.empty()) {
                std::error_code ec;
                if (fs::equivalent(path, self->file, ec))
                    throw std::runtime_error(_("Choose a different file to keep the editable project."));
            }
            request->done(path);
        } catch (const std::exception& e) {
            self->info(_("File Operation Failed"), e.what());
        }
    };
    ++choosing;
    if (folder) {
        if (fs::path(suggestion).is_absolute()) {
            g_autoptr(GFile) initial = g_file_new_for_path(suggestion.c_str());
            gtk_file_dialog_set_initial_folder(dialog, initial);
        }
        gtk_file_dialog_select_folder(dialog, window(), cancellable, finish, request);
    } else if (suggestion.empty())
        gtk_file_dialog_open(dialog, window(), cancellable, finish, request);
    else {
        gtk_file_dialog_set_initial_name(dialog, suggestion.c_str());
        gtk_file_dialog_save(dialog, window(), cancellable, finish, request);
    }
}
namespace {
// Other project windows can update the list between opening the menu and saving a file.
std::vector<fs::path> recent_files(const fs::path& folder)
{
    std::vector<fs::path> recent;
    std::ifstream         input(folder / "recent");
    std::string           line;
    while (recent.size() < 10 && std::getline(input, line))
        if (!line.empty())
            recent.emplace_back(line);
    return recent;
}
} // namespace

void Window::remember(const fs::path& path)
{
    if (path == recovery || path.string().find('\n') != std::string::npos)
        return;
    auto recent = recent_files(setup_file.parent_path());
    recent.erase(std::remove(recent.begin(), recent.end(), path), recent.end());
    recent.insert(recent.begin(), path);
    if (recent.size() > 10)
        recent.resize(10);
    std::string text;
    for (auto& file : recent)
        text += file.string() + "\n";
    auto folder = setup_file.parent_path();
    if (g_mkdir_with_parents(folder.c_str(), 0700) == 0)
        g_file_set_contents_full((folder / "recent").c_str(), text.data(), text.size(), G_FILE_SET_CONTENTS_CONSISTENT, 0600, nullptr);
}
void Window::backup()
{
    if (busy || choosing || !history.dirty() || adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(window())))
        return;
    auto generation = history.generation();
    if (generation == backup_generation && g_file_test(recovery.c_str(), G_FILE_TEST_IS_REGULAR))
        return;
    job(_("Saving backup…"), [this, generation, path = recovery, p = project(), catalog = profiles] {
        // Backups can contain unpublished work. Keep them private.
        if (g_mkdir_with_parents(path.parent_path().c_str(), 0700) != 0)
            throw std::runtime_error(_("Cannot create the configuration folder."));
        save_project(path, p, ProjectFormat::Native, catalog.get());
        fs::permissions(path, fs::perms::owner_read | fs::perms::owner_write);
        return [this, generation] { backup_generation = generation; };
    });
}
void Window::bind_files()
{
    auto             folder = setup_file.parent_path();
    g_autofree char* token  = g_uuid_string_random();
    recovery                = folder / ("backup-" + std::to_string(getpid()) + "-" + token + ".3mf");
    auto backups            = [this] {
        std::vector<fs::path> paths;
        auto                  dir = setup_file.parent_path();
        if (fs::exists(dir))
            for (auto& item : fs::directory_iterator(dir)) {
                auto file = item.path();
                auto stem = file.stem().string();
                if (file == recovery || stem.rfind("backup-", 0) != 0 || file.extension() != ".3mf" || !item.is_regular_file() ||
                    item.is_symlink())
                    continue;
                pid_t pid    = 0;
                auto  parsed = std::from_chars(stem.data() + 7, stem.data() + stem.size(), pid);
                if (parsed.ec != std::errc{} || pid <= 0)
                    continue;
                if (kill(pid, 0) == -1 && errno == ESRCH)
                    paths.push_back(file);
            }
        std::sort(paths.begin(), paths.end(), [](auto& a, auto& b) { return fs::last_write_time(a) > fs::last_write_time(b); });
        return paths;
    };
    action("recent", nullptr, [this, backups] {
        Form f(_("Open Recent"), 480);
        auto add = [&](auto& path, bool recover) {
            auto row = f.detail(display_name(path.filename()), display_name(path.parent_path()));
            gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), true);
            adw_action_row_add_suffix(ADW_ACTION_ROW(row), gtk_image_new_from_icon_name("go-next-symbolic"));
            fired(row, "activated", [this, path, dialog = f.dialog, recover] {
                adw_dialog_close(dialog);
                open({path}, recover ? OpenMode::Recovery : OpenMode::Normal);
            });
        };
        auto copies = backups();
        if (!copies.empty()) {
            f.group(_("Recovery copies"), _("Open a backup as a new project."));
            for (auto& path : copies)
                add(path, true);
        }
        auto recent = recent_files(setup_file.parent_path());
        f.group(_("Recent projects and models"), recent.empty() ? _("Open or save a file to see it here.") : "");
        for (auto& path : recent)
            add(path, false);
        f.show(window());
    });
    try {
        if (!backups().empty())
            toast(_("Backups available in Open Recent"));
    } catch (const fs::filesystem_error&) {}
    backup_timer = g_timeout_add_seconds(
        120,
        [](gpointer data) -> gboolean {
            static_cast<Window*>(data)->backup();
            return G_SOURCE_CONTINUE;
        },
        this);
    auto replace = [this](fs::path path) {
        mesh_job([path](std::vector<Part> parts) {
            auto loaded = import_models(path);
            if (loaded.size() != 1)
                throw std::runtime_error(_("Choose a file containing one model."));
            auto& target  = parts.front();
            target.mesh   = loaded.front().mesh;
            target.source = path;
            target.facets.clear();
            return parts;
        });
    };
    action("replace", nullptr, [this, replace] { path_dialog(_("Replace Model"), "", replace); });
    action("reload", nullptr, [this, replace] {
        auto& pl = project().plate();
        replace(pl.parts.at(pl.selected).source);
    });
    action("inspect", nullptr, [this] { path_dialog(_("Inspect G-code or Sliced 3MF"), "", [this](auto path) { inspect(path); }); });
    auto stl = [this](bool all, bool separate) {
        auto parts = all ? project().plate().parts : project().plate().chosen();
        path_dialog(
            _("Export Geometry"), separate ? "" : "models.stl",
            [this, parts, separate](auto path) {
                job(_("Exporting geometry…"), [this, parts, separate, path] {
                    for (auto& part : parts)
                        if (part.has_modifiers())
                            throw std::runtime_error(_("STL cannot preserve modifiers. Export an Anycubic project instead."));
                    if (separate) {
                        auto dir = path / "Models";
                        if (!fs::create_directory(dir))
                            throw std::runtime_error(_("Choose a folder without a Models directory."));
                        int i = 0;
                        for (auto& p : parts)
                            export_stl(dir / ("model-" + std::to_string(++i) + ".stl"), p);
                    } else
                        export_stl(path, merged_mesh(parts));
                    return [this] { toast(_("Geometry exported")); };
                });
            },
            separate);
    };
    action("stl-selected", nullptr, [stl] { stl(false, false); });
    action("stl-all", nullptr, [stl] { stl(true, false); });
    action("stl-separate", nullptr, [stl] { stl(false, true); });
    auto share = [this](bool vendor) {
        path_dialog(_("Export 3MF"), vendor ? "anycubic.3mf" : "geometry.3mf", [this, vendor](auto path) {
            job(_("Exporting project…"), [this, vendor, path, p = project()] {
                save_project(path, p, vendor ? ProjectFormat::Presets : ProjectFormat::Geometry, profiles.get());
                return [this] { toast(_("3MF exported")); };
            });
        });
    };
    action("generic", nullptr, [share] { share(false); });
    action("vendor", nullptr, [share] { share(true); });
}
} // namespace SlicerKlein::Gnome
