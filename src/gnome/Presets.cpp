#include "Forms.hpp"
#include "application/Anycubic.hpp"
#include "application/Geometry.hpp"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>
#include <nlohmann/json.hpp>

namespace SlicerKlein::Gnome {
using namespace App;
namespace {
// Consult only APT's local index. No downloads or changes to the installation.
std::pair<std::string, std::string> package_versions()
{
    g_autoptr(GSubprocessLauncher)
        launcher = g_subprocess_launcher_new(GSubprocessFlags(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE));
    g_subprocess_launcher_setenv(launcher, "LC_ALL", "C", true);
    g_autoptr(GSubprocess)
        child             = g_subprocess_launcher_spawn(launcher, nullptr, "/usr/bin/apt-cache", "policy", "anycubicslicernext", nullptr);
    g_autofree char* text = nullptr;
    if (!child || !g_subprocess_communicate_utf8(child, nullptr, nullptr, &text, nullptr, nullptr) || !g_subprocess_get_successful(child))
        return {};
    std::istringstream input(text);
    std::string        token, installed, candidate;
    while (input >> token) {
        if (token == "Installed:")
            input >> installed;
        if (token == "Candidate:")
            input >> candidate;
    }
    return {installed, candidate};
}
std::string order_text(const std::vector<unsigned>& order)
{
    std::string text;
    for (auto id : order)
        text += (text.empty() ? "" : " ") + std::to_string(id);
    return text;
}
std::vector<unsigned> parse_order(std::string text)
{
    std::replace(text.begin(), text.end(), ',', ' ');
    std::istringstream    input(text);
    std::vector<unsigned> ids;
    unsigned              id;
    while (input >> id)
        ids.push_back(id);
    if (!input.eof())
        throw std::runtime_error(_("Enter slot numbers separated by spaces."));
    return ids;
}
} // namespace
void Window::bind_profiles()
{
    auto          folder      = setup_file.parent_path();
    auto          presets     = folder / "setups";
    auto          preferences = folder / "mouse.conf";
    auto          naming      = folder / "filename";
    std::ifstream saved_name(naming);
    std::getline(saved_name, filename_pattern);
    try {
        if (!filename_pattern.empty())
            export_stem(project(), _("Untitled"), filename_pattern);
    } catch (const std::exception&) {
        filename_pattern.clear();
    }
    std::ifstream(preferences) >> view.reverse_zoom >> view.swap_buttons >> view.perspective;
    action("preferences", "<Control>comma", [=] {
        Form f(_("Preferences"), 450);
        auto previous = preferred_language();
        f.group(_("Language"), _("Restart the application to use a different language."));
        auto language = f.choice(_("Interface language"), {_("System default"), "English", "Deutsch"},
                                 previous == "de" ? 2 :
                                 previous == "en" ? 1 :
                                                    0);
        f.group(_("3D view"));
        auto zoom        = f.toggle(_("Reverse scroll to zoom"), view.reverse_zoom);
        auto buttons     = f.toggle(_("Swap orbit and pan buttons"), view.swap_buttons);
        auto perspective = f.toggle(_("Perspective projection"), view.perspective);
        adw_action_row_set_subtitle(ADW_ACTION_ROW(perspective), _("Applies when orbiting. Axis views always use parallel lines."));
        f.group(_("Storage"));
        auto directory = f.detail(_("Open configuration folder"), folder.string());
        gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(directory), true);
        adw_action_row_add_suffix(ADW_ACTION_ROW(directory), gtk_image_new_from_icon_name("folder-open-symbolic"));
        fired(directory, "activated", [=] {
            if (g_mkdir_with_parents(folder.c_str(), 0700) != 0) {
                info(_("Cannot Open Folder"), folder.string());
                return;
            }
            g_autoptr(GFile) location           = g_file_new_for_path(folder.c_str());
            g_autoptr(GtkFileLauncher) launcher = gtk_file_launcher_new(location);
            gtk_file_launcher_launch(launcher, window(), nullptr, nullptr, nullptr);
        });
        f.show(window(), _("Apply"), [=] {
            fs::create_directories(folder);
            std::ofstream out(preferences);
            out.exceptions(std::ios::failbit | std::ios::badbit);
            out << active(zoom) << ' ' << active(buttons) << ' ' << active(perspective);
            out.close();
            std::string choice = index_of(language) == 2 ? "de" : index_of(language) == 1 ? "en" : "";
            if (previous != choice) {
                if (!g_file_set_contents_full((folder / "language").c_str(), choice.data(), choice.size(), G_FILE_SET_CONTENTS_CONSISTENT,
                                              0600, nullptr))
                    throw std::runtime_error(_("Cannot save language preference."));
                toast(_("Restart to change the language"));
            }
            view.reverse_zoom = active(zoom);
            view.swap_buttons = active(buttons);
            view.perspective  = active(perspective);
            view.queue_view();
        });
    });
    action("versions", nullptr, [this] {
        job(_("Reading installed versions…"), [this] {
            auto          versions = package_versions();
            auto          path     = profiles->resources() / "profiles" / "Anycubic.json";
            std::ifstream input(path);
            auto          data   = nlohmann::json::parse(input, nullptr, false);
            std::string   bundle = data.is_object() ? data.value("version", "") : "";
            return [this, versions, bundle] {
                Form f(_("Installation and Updates"), 525);
                f.group(_("Slicing engine"),
                        _("Slicer Klein uses the profiles and engine from Anycubic Slicer Next. Restart after updating them together."));
                f.detail(_("Executable"), engine.string());
                f.detail(_("Profile bundle"), bundle.empty() ? _("Unknown version") : bundle);
                auto& [installed, candidate] = versions;
                if (engine == Anycubic::DEFAULT_ENGINE && !installed.empty() && !candidate.empty() && candidate != "(none)") {
                    f.group(_("Local package index"),
                            _("The index may be out of date. Use the system software updater to refresh it and install updates."));
                    f.detail(_("Installed package"), installed);
                    f.detail(_("Available package"), candidate);
                } else
                    f.group(_("Package information unavailable"), _("Check the source of your engine installation for updates."));
                f.show(window());
            };
        });
    });
    action("help", "F1", [this] {
        Form        f(_("Help and Diagnostics"), 620);
        const char* tips[]       = {_("Use Ctrl+R for a quarter turn. Check the angle above the plate on symmetric models."),
                                    _("Ctrl-click two models and choose Design → Assemble Models to create a movable group."),
                                    _("Use Preview Options to check travel moves and retractions."),
                                    _("Try Single layer with the top view to inspect infill."),
                                    _("In Models, assign one PLA slot per object. Check the loaded spools before printing.")};
        g_autoptr(GDateTime) now = g_date_time_new_now_local();
        f.group(_("Tip of the day"), tips[g_date_time_get_day_of_year(now) % std::size(tips)]);
        f.group(_("First print"));
        f.detail(_("1. Check your printer"), _("Match your exact nozzle and filament. Open a file or try the key tag."));
        f.detail(_("2. Prepare the plate"),
                 _("Drag to move. Ctrl-click to select more models. Open Design to add shapes, cut or measure."));
        f.detail(_("3. Check every layer"),
                 _("Choose Preview to slice. Inspect the first layer, support and filament changes before exporting."));
        f.detail(_("4. Print the plate"),
                 _("For Kobra 4, choose Print in Preview (Ctrl+P) and review the loaded spools. Use Export G-code (Ctrl+E) for USB."));
        f.group(_("Local installation"));
        std::string version, stamp;
        std::ifstream(profiles->resources() / "build-version.txt") >> version;
        std::ifstream(profiles->resources() / "build-timestamp.txt") >> stamp;
        if (!version.empty())
            f.detail(_("Resource version"), version + " · " + stamp);
        f.detail(_("Slicing engine"),
                 engine.string() + (g_file_test(engine.c_str(), G_FILE_TEST_IS_EXECUTABLE) ? "" : " · " + std::string(_("Unavailable"))));
        f.detail(_("Printer and nozzle profiles"), std::to_string(profiles->machines().size()));
        f.detail(_("Current printer"), project().machine);
        f.detail(_("Network"), g_network_monitor_get_network_available(g_network_monitor_get_default()) ?
                                   _("Network available · No printer connection tested") :
                                   _("Offline"));
        f.show(window());
    });
    action("slots", nullptr, [this] {
        Form                     f(_("Filament Slots"), 610);
        auto                     choices = profiles->compatible_slots(project());
        std::vector<std::string> labels;
        for (auto& id : choices)
            labels.push_back(id.substr(0, id.find(" @")));
        f.group(_("Spools"), _("Match your loaded PLA. Only use slots 5–8 with a second feeder. Set slot 1 in Print Setup."));
        std::vector<GtkWidget*> spools, colors;
        for (unsigned id = 1; id <= 8; ++id) {
            auto label  = _("Slot ") + std::to_string(id);
            auto it     = std::find(choices.begin(), choices.end(), project().material(id));
            auto row    = id == 1 ? f.detail(label, labels.at(it - choices.begin())) : f.choice(label, labels, it - choices.begin());
            auto dialog = gtk_color_dialog_new();
            gtk_color_dialog_set_with_alpha(dialog, false);
            auto color = gtk_color_dialog_button_new(dialog);
            gtk_widget_set_tooltip_text(color, (_("Color for ") + label).c_str());
            gtk_widget_set_valign(color, GTK_ALIGN_CENTER);
            GdkRGBA c{};
            gdk_rgba_parse(&c, slot_color(project(), id).c_str());
            gtk_color_dialog_button_set_rgba(GTK_COLOR_DIALOG_BUTTON(color), &c);
            adw_action_row_add_suffix(ADW_ACTION_ROW(row), color);
            spools.push_back(row);
            colors.push_back(color);
        }
        f.show(window(), _("Apply"), [=] {
            auto p = project();
            p.materials.clear();
            for (unsigned id = 1; id <= 8; ++id) {
                auto             c    = gtk_color_dialog_button_get_rgba(GTK_COLOR_DIALOG_BUTTON(colors[id - 1]));
                g_autofree char* text = g_strdup_printf("#%02X%02X%02X", int(c->red * 255 + .5), int(c->green * 255 + .5),
                                                        int(c->blue * 255 + .5));
                p.colors[id]          = text;
                if (id > 1) {
                    auto material = choices.at(index_of(spools[id - 1]));
                    if (material != p.filament)
                        p.materials[id] = material;
                }
            }
            profiles->validate(p);
            edit(std::move(p));
        });
    });
    action("purge", nullptr, [this] {
        auto& pl  = project().plate();
        auto  bed = profiles->machine(project()).bed;
        Form  f(_("Purging and Tower"), 590);
        f.group(_("Prime tower"), _("Leave room for the tower and its brim. Check placement in Preview."));
        auto                           x = f.number(_("X (mm)"), 0, bed.x(), .1, pl.tower_x);
        auto                           y = f.number(_("Y (mm)"), 0, bed.y(), .1, pl.tower_y);
        std::map<unsigned, GtkWidget*> entries;
        auto                           count = profiles->slot_count(project());
        for (unsigned a = 0; a < count; a++) {
            f.group(_("From slot ") + std::to_string(1 + a));
            for (unsigned b = 0; b < count; b++)
                if (a != b) {
                    unsigned key = 8 * a + b;
                    entries[key] = f.number(_("To slot ") + std::to_string(1 + b) + " (mm³)", 0, 1000, 1,
                                            pl.purge.count(key) ? pl.purge.at(key) : 280);
                }
        }
        f.show(window(), _("Apply"), [=] {
            auto  p    = project();
            auto& pl   = p.plate();
            pl.tower_x = number(x);
            pl.tower_y = number(y);
            for (auto& [id, entry] : entries)
                pl.purge[id] = number(entry);
            profiles->validate(p);
            edit(std::move(p));
        });
    });
    action("order", nullptr, [this] {
        auto& pl = project().plate();
        Form  f(_("Filament Order"), 600);
        f.group(_("Printing sequence"), _("Enter each slot once, separated by spaces. Leave an order blank for automatic printing. Clear a "
                                          "range’s order to remove it."));
        auto first = f.text(_("First layer"), order_text(pl.first_order));
        struct Range
        {
            GtkWidget *order, *from, *to;
        };
        auto ranges = std::make_shared<std::vector<Range>>();
        auto add    = [f, ranges](LayerOrder range) mutable {
            f.group(_("Layer range ") + std::to_string(ranges->size() + 1));
            auto from  = f.number(_("From layer"), 2, 100000, 1, range.from);
            auto to    = f.number(_("Through layer"), 2, 100000, 1, range.to);
            auto order = f.text(_("Slot order"), order_text(range.slots));
            ranges->push_back({order, from, to});
            return from;
        };
        for (auto& range : pl.layer_orders)
            add(range);
        if (ranges->empty())
            add({2, 10, {}});
        auto more = gtk_button_new_from_icon_name("list-add-symbolic");
        gtk_widget_set_tooltip_text(more, _("Add Layer Range"));
        adw_header_bar_pack_start(f.header, more);
        clicked(more, [this, add, ranges, more]() mutable {
            unsigned last = number(ranges->back().to);
            if (last == 100000) {
                info(_("Set an End Layer"), _("Lower the last range’s end layer before adding another range."));
                gtk_widget_grab_focus(ranges->back().to);
                return;
            }
            gtk_widget_grab_focus(add({last + 1, std::min(last + 10, 100000u), {}}));
            gtk_widget_set_sensitive(more, ranges->size() < 100);
        });
        gtk_widget_set_sensitive(more, ranges->size() < 100);
        f.show(window(), _("Apply"), [=] {
            auto  p           = project();
            auto& plate       = p.plate();
            plate.first_order = parse_order(content(first));
            plate.layer_orders.clear();
            for (auto& row : *ranges) {
                auto order = parse_order(content(row.order));
                if (!order.empty())
                    plate.layer_orders.push_back({unsigned(number(row.from)), unsigned(number(row.to)), order});
            }
            std::sort(plate.layer_orders.begin(), plate.layer_orders.end(), [](auto& a, auto& b) { return a.from < b.from; });
            profiles->validate(p);
            edit(std::move(p));
        });
    });
    action("name-setup", nullptr, [=] {
        Form f(_("Save Print Setup"), 290);
        f.group(_("New setup"), _("Includes printer, nozzle, process, materials, colors and custom print settings."));
        auto name = f.text(_("Name"), "");
        f.show(window(), _("Save"), [=] {
            auto key = content(name);
            if (key.empty() || key.size() > 100 || key.front() == '.' || key.find('/') != key.npos)
                throw std::runtime_error(_("Choose a short name without slashes."));
            auto path = presets / (key + ".json");
            if (fs::exists(path))
                throw std::runtime_error(_("A setup with that name already exists."));
            profiles->save_setup(project(), path);
            toast(_("Print setup saved"));
        });
    });
    auto compare = [this](fs::path file, bool local) {
        if (fs::file_size(file) > 1024 * 1024)
            throw std::runtime_error(_("Setup file is too large."));
        auto candidate = profiles->load_setup(file);
        Form f(_("Compare Print Setups"), 550);
        f.group(file.stem().string(),
                _("Applying replaces the print setup on every plate. Check model positions after changing printers."));
        auto pair = [&](auto label, auto current, auto proposed) {
            f.detail(label, current == proposed ? current : current + "  →  " + proposed);
        };
        pair(_("Printer"), project().machine, candidate.machine);
        pair(_("Filament"), project().filament, candidate.filament);
        pair(_("Process"), project().process, candidate.process);
        for (auto& field : profiles->fields(candidate)) {
            auto current = profiles->value(project(), field.key), proposed = profiles->value(candidate, field.key);
            if (current != proposed)
                pair(_(field.label.c_str()), current, proposed);
        }
        candidate.plates = project().plates;
        candidate.active = project().active;
        auto removed     = profiles->adapt_settings(candidate, project());
        if (!removed.empty()) {
            f.group(_("Settings that will be removed"));
            for (auto& line : removed)
                f.detail(line, "");
        }
        if (local) {
            auto remove = gtk_button_new_from_icon_name("user-trash-symbolic");
            gtk_widget_set_tooltip_text(remove, _("Delete Setup"));
            adw_header_bar_pack_start(f.header, remove);
            clicked(remove, [this, file, dialog = f.dialog] {
                Form confirm(_("Delete Setup?"), 260);
                confirm.group(file.stem().string(), _("The current project will keep its settings."));
                confirm.show(window(), _("Delete"), [this, file, dialog] {
                    fs::remove(file);
                    adw_dialog_close(dialog);
                    toast(_("Setup deleted"));
                });
            });
        }
        f.show(window(), _("Apply"), [=]() mutable { edit(candidate); });
    };
    action("manage", nullptr, [=] {
        std::vector<fs::path> paths;
        if (fs::exists(presets))
            for (auto& file : fs::directory_iterator(presets))
                if (file.path().extension() == ".json")
                    paths.push_back(file.path());
        std::sort(paths.begin(), paths.end());
        Form f(_("Saved Print Setups"), 480);
        f.group(_("Choose a setup"),
                paths.empty() ? _("Use Save Setup As to create your first setup.") : _("Review differences before applying or deleting."));
        for (auto& path : paths) {
            auto row = f.detail(path.stem().string(), "");
            gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), true);
            adw_action_row_add_suffix(ADW_ACTION_ROW(row), gtk_image_new_from_icon_name("go-next-symbolic"));
            fired(row, "activated", [=, dialog = f.dialog] {
                try {
                    adw_dialog_close(dialog);
                    compare(path, true);
                } catch (const std::exception& e) {
                    info(_("Cannot Load Setup"), e.what());
                }
            });
        }
        f.show(window());
    });
    action("import-setup", nullptr, [=] { path_dialog(_("Import Print Setup"), "", [compare](auto path) { compare(path, false); }); });
    action("export-setup", nullptr, [this] {
        path_dialog(_("Export Print Setup"), "setup.json", [this](auto path) {
            profiles->save_setup(project(), path);
            toast(_("Setup exported"));
        });
    });
    action("output", nullptr, [this, naming] {
        Form f(_("Output Settings"), 680);
        f.group(_("Export file name"),
                _("Leave blank for the default. Available fields are {project}, {plate}, {number}, {printer}, {filament} and {process}."));
        auto pattern = f.text(_("Name without extension"), filename_pattern);
        f.group(_("Custom printer commands"), _("Review every command before enabling it. These replace the printer defaults. Restoring "
                                                "defaults also removes custom commands at specific layers."));
        auto                              reset   = f.toggle(_("Restore printer defaults"), false);
        auto                              approve = f.toggle(_("I have reviewed all custom commands"), false);
        std::map<std::string, GtkWidget*> editors;
        for (auto [key, title] :
             std::initializer_list<std::pair<const char*, const char*>>{{"machine_start_gcode", _("Start of print")},
                                                                        {"machine_end_gcode", _("End of print")},
                                                                        {"before_layer_change_gcode", _("Before layer change")},
                                                                        {"layer_change_gcode", _("After layer change")},
                                                                        {"change_filament_gcode", _("Filament change")},
                                                                        {"template_custom_gcode", _("Layer template")}}) {
            f.group(title);
            editors[key] = f.code(project().commands.count(key) ? project().commands.at(key) : profiles->value(project(), key));
        }
        for (auto& pl : project().plates)
            for (auto& [z, code] : pl.custom) {
                f.group(pl.name + " · " + decimal(z) + " mm");
                auto review = f.code(code);
                gtk_text_view_set_editable(GTK_TEXT_VIEW(review), false);
                gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(review), false);
            }
        auto enable_editing = [=] {
            gtk_widget_set_sensitive(approve, !active(reset));
            for (auto& [key, editor] : editors)
                gtk_widget_set_sensitive(editor, !active(reset));
        };
        changed(reset, "active", enable_editing);
        for (auto& [key, editor] : editors)
            fired(gtk_text_view_get_buffer(GTK_TEXT_VIEW(editor)), "changed",
                  [approve] { adw_switch_row_set_active(ADW_SWITCH_ROW(approve), false); });
        f.show(window(), _("Apply"), [=] {
            auto value = content(pattern);
            if (!value.empty())
                export_stem(project(), file.empty() ? _("Untitled") : file.stem().string(), value);
            auto p = project();
            p.commands.clear();
            if (active(reset)) {
                for (auto& pl : p.plates)
                    pl.custom.clear();
                p.commands_approved = false;
            } else {
                for (auto& [key, editor] : editors) {
                    auto code = code_text(editor);
                    if (code != profiles->value(p, key))
                        p.commands[key] = code;
                }
                bool custom = !p.commands.empty() ||
                              std::any_of(p.plates.begin(), p.plates.end(), [](auto& plate) { return !plate.custom.empty(); });
                if (custom && !active(approve))
                    throw std::runtime_error(_("Review the commands or restore defaults."));
                p.commands_approved = custom;
            }
            profiles->validate(p);
            if (filename_pattern != value) {
                fs::create_directories(naming.parent_path());
                if (!g_file_set_contents_full(naming.c_str(), value.data(), value.size(), G_FILE_SET_CONTENTS_CONSISTENT, 0600, nullptr))
                    throw std::runtime_error(_("Could not save the export name."));
                filename_pattern = value;
            }
            if (active(reset) || p.commands != project().commands || p.commands_approved != project().commands_approved)
                edit(std::move(p));
        });
    });
    action("calibrate", nullptr, [this] {
        Form f(_("Calibration"), 595);
        f.group(_("Compare test prints"), _("Create three new plates, one per value. Use Slice All, print the labeled files, then apply "
                                            "the best value in Advanced Settings."));
        std::vector<Field>       options;
        std::vector<std::string> names;
        for (auto& field : profiles->fields(project())) {
            auto& key = field.key;
            if (key == "outer_wall_speed" || key == "filament_flow_ratio" || key == "pressure_advance" ||
                key == "filament_retraction_length" || key == "filament_max_volumetric_speed" || key == "outer_wall_jerk" ||
                key == "outer_wall_acceleration" || key == "nozzle_temperature_BRASS" || key == "nozzle_temperature_HS") {
                options.push_back(field);
                names.push_back(key == "outer_wall_speed"               ? _("Vertical fine artifacts · speed") :
                                key.rfind("nozzle_temperature", 0) == 0 ? _("Nozzle temperature") :
                                                                          _(field.label.c_str()));
            }
        }
        if (options.empty())
            throw std::runtime_error(_("No calibration tests are available for this setup."));
        auto setting  = f.choice(_("Test"), names);
        auto guidance = f.detail(_("What to look for"), "");
        auto mid      = f.number(_("Middle value"), 0, 30000, .001, 1);
        auto step     = f.number(_("Step each way"), .001, 5000, .001, 1);
        auto update   = [=] {
            auto   field = options.at(index_of(setting));
            double v     = std::stod(profiles->value(project(), field.key));
            auto&  key   = field.key;
            auto   tip   = key == "filament_flow_ratio" ?
                                 _("Choose the smoothest top without gaps or ridges.") :
                             key == "filament_retraction_length" ?
                                 _("Look for the least stringing between posts without gaps after travel.") :
                             key == "pressure_advance" ?
                                 _("Choose the sharpest corners without bulges or gaps.") :
                             key == "filament_max_volumetric_speed" ?
                                 _("The wall speed increases to reach the highest test flow. Check actual flow in Preview and stop below the "
                                         "first sign of underextrusion.") :
                             key.rfind("nozzle_temperature", 0) == 0 ?
                                 _("Compare bridges, stringing and layer bonding. The first layer keeps the normal adhesion temperature.") :
                             key == "outer_wall_speed" ?
                                 _("Check Preview for actual speed. Look for vertical bands under side lighting.") :
                                 _("Compare echoes after corners. This tests motion settings and leaves firmware compensation unchanged.");
            adw_action_row_set_subtitle(ADW_ACTION_ROW(guidance), tip);
            bool   temperature = key.rfind("nozzle_temperature", 0) == 0;
            double unit        = temperature ? 5 : field.step;
            double low = std::ceil(field.minimum / unit) * unit, high = std::floor(field.maximum / unit) * unit;
            double delta = temperature ? unit : std::max(unit, std::round(v * .05 / unit) * unit);
            delta        = std::min(delta, std::floor((high - low) / (2 * unit)) * unit);
            v            = std::clamp(std::round(v / unit) * unit, low + delta, high - delta);
            adw_spin_row_set_value(ADW_SPIN_ROW(mid), v);
            adw_spin_row_set_value(ADW_SPIN_ROW(step), delta);
        };
        changed(setting, "selected", update);
        update();
        f.show(window(), _("Create Plates"), [=] {
            auto field = options.at(index_of(setting));
            auto p     = project();
            if (p.plates.size() > 253)
                throw std::runtime_error(_("Remove some plates before adding a test."));
            std::vector<std::string> values;
            for (int i = -1; i <= 1; i++) {
                auto v = decimal(number(mid) + i * number(step));
                if (!field.accepts(v))
                    throw std::runtime_error(_("Keep all test values in range ") + decimal(field.minimum) + " – " + decimal(field.maximum));
                values.push_back(v);
            }
            auto name        = names.at(index_of(setting));
            auto key         = field.key;
            auto calibration = profiles->resources() / "calib";
            job(_("Preparing calibration plates…"), [this, p = std::move(p), values, name, key, calibration]() mutable {
                auto model   = primitive(Shape::Box, 25, 10);
                auto fixture = [&](auto path) {
                    auto part = load_mesh(calibration / path);
                    part.source.clear();
                    return part;
                };
                if (key == "filament_retraction_length")
                    model = cut(fixture("retraction/retraction_tower.stl"), 2, 15.4f)[0];
                if (key == "outer_wall_speed")
                    model = cut(fixture("vfa/VFA.stl"), 2, 10.01f)[0];
                if (key == "outer_wall_acceleration" || key == "outer_wall_jerk")
                    model = fixture("input_shaping/fast_tower_test.stl");
                if (key == "pressure_advance")
                    model = cut(fixture("pressure_advance/tower_with_seam.stl"), 2, 12)[0];
                if (key == "filament_flow_ratio")
                    model = primitive(Shape::Box, 30, 2);
                double speed = 0;
                if (key == "filament_max_volumetric_speed") {
                    model         = resize_model(model, {6, 1, 1});
                    double height = std::stod(profiles->value(p, "layer_height"));
                    double width  = std::stod(profiles->value(p, "outer_wall_line_width"));
                    // The slicer models a deposited line as a rectangle with round ends.
                    auto area    = height * (width - height * (1 - M_PI / 4));
                    speed        = std::ceil(std::stod(values.back()) / area);
                    double limit = std::min(
                        {600., std::stod(profiles->value(p, "machine_max_speed_x")), std::stod(profiles->value(p, "machine_max_speed_y"))});
                    if (!(speed >= 1 && speed <= limit))
                        throw std::runtime_error(_("Use a thicker layer or a lower flow to stay within the printer’s speed limit."));
                }
                p.active = p.plates.size();
                for (auto& v : values) {
                    if (key.rfind("nozzle_temperature", 0) == 0) {
                        auto temp = std::stoi(v);
                        if (temp % 5 != 0)
                            throw std::runtime_error(_("Choose temperatures in steps of 5 °C to match the engraved labels."));
                        auto  tower = fixture("temperature_tower/temperature_tower.stl");
                        float low   = (350 - temp) * 2 + .001f;
                        model       = cut(cut(tower, 2, low + 10)[0], 2, low)[1];
                    }
                    model.name = name + " " + v;
                    Plate plate{model.name, {model}, 0};
                    plate.overrides[key] = v;
                    if (key == "pressure_advance")
                        plate.overrides["enable_pressure_advance"] = "1";
                    if (speed > 0)
                        plate.overrides["outer_wall_speed"] = decimal(speed);
                    if (speed > 0 || key == "outer_wall_speed" || key == "filament_retraction_length" || key == "pressure_advance") {
                        plate.overrides["top_shell_layers"]      = "0";
                        plate.overrides["sparse_infill_density"] = "0";
                        plate.overrides["wall_loops"]            = key == "filament_retraction_length" ? "2" : "1";
                    }
                    plate.arrange(profiles->machine(p).bed);
                    p.plates.push_back(std::move(plate));
                }
                profiles->validate(p);
                return [this, p = std::move(p)]() mutable {
                    edit(std::move(p));
                    view.fit(true);
                };
            });
        });
    });
}
} // namespace SlicerKlein::Gnome
