// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Viewport.hpp"
#include "PrinterCoordinator.hpp"
#include "PrinterList.hpp"
#include <adwaita.h>
#include <functional>
#include <memory>

namespace SlicerKlein::Gnome {
inline App::fs::path config_directory() { return App::fs::path(g_get_user_config_dir()) / "slicer-klein"; }
#ifdef __APPLE__
void mac_panel(GtkWindow* parent, const char* title, const App::fs::path& initial, GCancellable* cancel,
               std::function<void(App::fs::path)> done, bool application = false);
#endif
void                 setup_language();
std::string          preferred_language();
using Action = std::function<void()>;
void clicked(GtkWidget* widget, Action action);
void changed(gpointer object, const char* property, Action action);
void fired(gpointer object, const char* signal, Action action);
void on_response(AdwAlertDialog* dialog, const char* response, Action action);

class Window
{
public:
    explicit Window(GtkApplication* application, std::unique_ptr<App::Lan::PrinterService> printers = {});
    ~Window();
    void present();
    void export_result(const App::fs::path& path);
    enum class OpenMode { Normal, NewProject, Recovery, AddModels };
    void                offer_projects(std::vector<App::fs::path> paths, Action create);
    void                open(std::vector<App::fs::path> paths, OpenMode mode = OpenMode::Normal);
    GtkWindow*          window() const { return GTK_WINDOW(get("window")); }
    GObject*            get(const char* id) const { return gtk_builder_get_object(builder.get(), id); }
    GtkWidget*          widget(const char* id) const { return GTK_WIDGET(get(id)); }
    bool                working() const { return busy; }
    const App::Project& project() const { return history.project; }
    const App::Result*  preview() const { return result.get(); }

private:
    GtkApplication*                                        app;
    std::unique_ptr<GtkBuilder, decltype(&g_object_unref)> builder;
    Viewport                                               view;
    std::shared_ptr<App::Profiles>                         profiles;
    App::fs::path                                          engine, file;
    const App::fs::path                                    setup_file = config_directory() / "defaults.json";
    App::Project                                           initial;
    App::History                                           history;
    std::shared_ptr<App::Result>                           result;
    std::shared_ptr<std::atomic_bool>                      cancel;
    bool                                                   syncing = false, busy = false, closing = false;
    std::map<std::string, GtkWidget*>                      rows;
    std::map<std::string, std::vector<std::string>>        values;
    GtkWidget *                                            volume = nullptr, *help = nullptr, *model_size = nullptr, *model_tools = nullptr;
    // Editing keys that a focused text field must be able to handle first.
    GtkShortcutController*             text_shortcuts = nullptr;
    std::map<std::string, std::string> text_accels;
    void                               action(const char* name, const char* shortcut, Action fn);
    void                               enable(const char* name, bool on);
    void                               bind_actions();
#ifdef __APPLE__
    void bind_mac_menus();
#endif
    void                               setup();
    void                               rename_plate();
    void                               sync_settings();
    void                               advanced();
    enum class FileAction { Open, Save, Gcode, Package };
    void choose(FileAction operation, Action after = {});
    void save(App::fs::path path, Action after = {});
    void ask_to_save(Action next);
    void job(const char* status, std::function<Action()> run);
    void finish_closing(bool failed);
    void slice(bool all = false);
    void inspect(const App::fs::path& path, unsigned plate = 0);
    void edit(App::Project next);
    void select(int index, bool extend = false);
    void bind_editor();
    void bind_design();
    void sync_editor(bool preview);
    void clear_tools();
    void show_measurement();
    void mesh_job(std::function<std::vector<App::Part>(std::vector<App::Part>)> operation, bool arrange = false);
    // A desktop portal can answer after this window is gone. Requests hold this weakly.
    std::shared_ptr<Window*> lifetime = std::make_shared<Window*>(this);
    unsigned                 choosing = 0; // Open file dialogs. Backups wait for the answer.
    void        path_dialog(const char* title,
                            std::string suggestion,
                            std::function<void(App::fs::path)> callback,
                            bool folder = false,
                            GCancellable* cancellable = nullptr);
    void        bind_files();
    void        backup();
    void        remember(const App::fs::path& path);
    std::string printer_addresses, last_printer_name, last_printer_model, filename_pattern;
    App::Lan::Device       last_printer; // Only the address is persisted. A local selection supplies the live identity.
    PrinterCoordinator     printers;
    AdwDialog*             printer_dialog = nullptr;
    PrinterList            printer_list;
    void                   probe_printers(std::optional<std::string> hosts, App::Lan::Completion<App::Lan::Reports> done, Grant owner = {});
    void                   bind_printers();
    void                   bind_monitor();
    void                   monitor_printer(const App::Lan::Report& data);
    void                   sync_monitor();
    void                   own_printer_dialog(AdwDialog* dialog);
    void                   leave_printer_dialog();
    void                   begin_printer_job(const char* status);
    void                   finish_printer_job(Action finish);
    void                   printer_setup();
    void                   list_printers();
    void                   check_printers(std::optional<std::string> hosts, App::Lan::Device expected = {}, bool show_status = false);
    void                   select_printer(const App::Lan::Report& report);
    void                   show_printer(const App::Lan::Report& data);
    void                   request_control(App::Lan::Action action, Grant grant = {});
    void                   loaded_spools();
    App::Lan::PrintRequest print_request(const App::Lan::Report& data) const;
    void                   review_print(const App::Lan::Report& data, std::shared_ptr<PrintReview> review = {});
    void                   send_print(App::Lan::PrintRequest request, std::shared_ptr<PrintReview> review);
    void                   print_history();
#ifdef KLEIN_MCP
    friend class PrinterTools;
    struct Sharing;
    std::shared_ptr<Sharing> sharing;
    void                     bind_sharing(AdwBreakpoint* small);
#endif
    void                                  bind_profiles();
    void                                  bind_preview();
    std::function<void(int, std::string)> progress();
    void                                  plate_result(std::shared_ptr<App::Result> output);
    void                                  switch_plate(size_t index);

    std::vector<App::Part>                         clipboard;
    std::map<size_t, std::shared_ptr<App::Result>> results;
    guint                                          backup_timer      = 0;
    size_t                                         backup_generation = 0;
    App::fs::path                                  recovery;
    std::function<void(int, int, App::Vec)>        surface_tool;
    float                                          spacing     = 6;
    bool                                           auto_rotate = false;
    size_t                                         trace_layer = 0;
    std::optional<size_t>                          live_job;
    void                                           sync_live_layer(const App::Lan::Report* printing);
    void                                           trace_move(size_t layer);
    void                                           show_key(bool preview);
    void                                           show_layer_tools();
    void                                           add(std::vector<App::Part> parts, OpenMode mode = OpenMode::Normal);
    void                                           invalidate();
    void                                           refresh();
    void                                           update_layer();
    void                                           toast(const std::string& text);
    void                                           info(const char* title, const std::string& text);
    bool                                           close();
};
} // namespace SlicerKlein::Gnome
