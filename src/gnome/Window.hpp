#pragma once
#include "Viewport.hpp"
#include "application/lan/PrinterService.hpp"
#include <adwaita.h>
#include <functional>
#include <memory>

namespace SlicerKlein::Gnome {
inline App::fs::path config_directory() { return App::fs::path(g_get_user_config_dir()) / "slicer-klein"; }
void                 setup_language();
std::string          preferred_language();
using Action = std::function<void()>;
void clicked(GtkWidget* widget, Action action);
void changed(gpointer object, const char* property, Action action);
void fired(gpointer object, const char* signal, Action action);

class PrinterMonitor;
class Window
{
public:
    explicit Window(GtkApplication* application, std::unique_ptr<App::Lan::PrinterService> printers = {});
    ~Window();
    void                present();
    void                export_result(const App::fs::path& path);
    void                open(std::vector<App::fs::path> paths);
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
    void                                                   action(const char* name, const char* shortcut, Action fn);
    void                                                   enable(const char* name, bool on);
    void                                                   bind_actions();
    void                                                   setup();
    void                                                   rename_plate();
    void                                                   sync_settings();
    void                                                   advanced();
    enum class FileAction { Open, Save, Gcode, Package };
    void        choose(FileAction operation, Action after = {});
    void        save(App::fs::path path, Action after = {});
    void        ask_to_save(Action next);
    void        job(const char* status, std::function<Action()> run);
    void        slice();
    void        inspect(const App::fs::path& path, unsigned plate = 0);
    void        edit(App::Project next);
    void        select(int index, bool extend = false);
    void        bind_editor();
    void        bind_design();
    void        sync_editor(bool preview);
    void        clear_tools();
    void        show_measurement();
    void        mesh_job(std::function<std::vector<App::Part>(std::vector<App::Part>)> operation, bool arrange = false);
    void        path_dialog(const char* title, std::string suggestion, std::function<void(App::fs::path)> callback, bool folder = false);
    void        bind_files();
    void        remember(const App::fs::path& path);
    std::string printer_addresses, last_printer, filename_pattern;
    std::unique_ptr<App::Lan::PrinterService>      printers;
    std::shared_ptr<PrinterMonitor>                monitor;
    AdwDialog*                                     printer_dialog    = nullptr;
    bool                                           checking_printers = false;
    void                                           bind_printers();
    void                                           own_printer_dialog(AdwDialog* dialog);
    void                                           leave_printer_dialog();
    void                                           begin_printer_job(const char* status);
    void                                           finish_printer_job(Action finish);
    void                                           printer_setup(bool printing);
    void                                           check_printers(bool printing, bool discover, std::string address = {});
    void                                           show_printer(const App::Lan::Report& data);
    void                                           review_print(const App::Lan::Report& data);
    void                                           send_print(App::Lan::PrintRequest request);
    void                                           print_history();
    void                                           bind_profiles();
    void                                           bind_preview();
    std::function<void(int, std::string)>          progress(std::string prefix = {});
    void                                           plate_result(std::shared_ptr<App::Result> output);
    void                                           switch_plate(size_t index);
    void                                           slice_all();
    std::vector<App::Part>                         clipboard;
    std::map<size_t, std::shared_ptr<App::Result>> results;
    std::vector<App::fs::path>                     recent;
    guint                                          backup_timer = 0;
    App::fs::path                                  recovery, recovering;
    std::function<void(int, int, App::Vec)>        surface_tool;
    float                                          spacing     = 6;
    bool                                           auto_rotate = false;
    size_t                                         trace_layer = 0;
    void                                           trace_move(size_t layer);
    void                                           show_key(bool preview);
    void                                           show_layer_tools();
    void                                           add(std::vector<App::Part> parts);
    void                                           invalidate();
    void                                           refresh();
    void                                           update_layer();
    void                                           toast(const std::string& text);
    void                                           info(const char* title, const std::string& text);
    bool                                           close();
};
} // namespace SlicerKlein::Gnome
