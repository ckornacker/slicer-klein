// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "Forms.hpp"
#include "application/Controller.hpp"
#include <algorithm>
#include <cmath>
#include <sstream>
#include <utility>

namespace SlicerKlein::Gnome {
using namespace App;
void Window::switch_plate(size_t index)
{
    clear_tools();
    history.project.active = index;
    auto it                = results.find(index);
    plate_result(it == results.end() ? nullptr : it->second);
}

void Window::plate_result(std::shared_ptr<Result> output)
{
    gtk_check_button_set_active(GTK_CHECK_BUTTON(get("live")), false);
    trace_layer      = 0;
    result           = std::move(output);
    syncing          = true;
    view.start_layer = 1;
    view.move_limit  = 0;
    view.features    = 31;
    view.tool = view.scheme = view.markers = 0;
    adw_toggle_group_set_active(ADW_TOGGLE_GROUP(get("mode")), result ? 1 : 0);
    if (result) {
        auto slider = GTK_RANGE(get("layers"));
        gtk_range_set_range(slider, 1, result->layers.size());
        gtk_range_set_value(slider, result->layers.size());
    }
    syncing = false;
    refresh();
}
std::function<void(int, std::string)> Window::progress()
{
    auto flag = std::weak_ptr<std::atomic_bool>(cancel);
    return [this, flag](int percent, std::string text) {
        auto update = new Action([this, flag, message = std::to_string(percent) + "%  ·  " + text] {
            if (!flag.expired() && cancel == flag.lock())
                gtk_label_set_text(GTK_LABEL(get("summary")), message.c_str());
        });
        g_idle_add_full(
            G_PRIORITY_DEFAULT,
            [](gpointer data) -> gboolean {
                (*static_cast<Action*>(data))();
                return G_SOURCE_REMOVE;
            },
            update, [](gpointer data) { delete static_cast<Action*>(data); });
    };
}
void Window::slice(bool all)
{
    auto plan = std::make_shared<SlicePlan>(history, all ? std::nullopt : std::optional{project().active});
    cancel    = std::make_shared<std::atomic_bool>(false);
    job(all ? _("Slicing plates…") : _("Slicing plate…"),
        [this, plan, all, flag = cancel, catalog = profiles, binary = engine, update = progress()] {
            auto batch = plan->run(*catalog, binary, *flag, update);
            return [this, plan, all, batch = std::move(batch)] {
                plan->publish(history, results, batch);
                switch_plate(results.count(project().active) ? project().active : batch.begin()->first);
                view.fit(true);
                if (all)
                    toast(_("All populated plates sliced"));
            };
        });
}
void Window::show_layer_tools()
{
    if (!result)
        return;
    const auto n  = size_t(gtk_range_get_value(GTK_RANGE(get("layers"))));
    auto       z  = result->layers[n - 1].z;
    auto&      pl = project().plate();
    Form       f(_("Layer Actions"), 470);
    f.group(_("Layer ") + std::to_string(n) + " · " + decimal(z) + " mm",
            _("The slicer applies actions by height. Slice again to check the result."));
    std::vector<std::string> options = {_("Remove action"), _("Pause printing")};
    if (profiles->supports_slots(project()))
        for (int i = 1; i <= 8; i++)
            options.push_back(_("Switch to slot ") + std::to_string(i));
    auto custom = options.size();
    options.push_back(_("Custom G-code"));
    options.push_back(_("Use layer template"));
    auto row        = f.choice(_("Action"), options, pl.custom.count(z) ? custom : pl.changes.count(z) ? pl.changes.at(z) + 1 : 1);
    auto code       = f.text(_("Printer command"), pl.custom.count(z) ? pl.custom.at(z) : "");
    auto visibility = [=] { gtk_widget_set_visible(code, index_of(row) == custom); };
    changed(row, "selected", visibility);
    visibility();
    auto clear = f.toggle(_("Remove all layer actions"), false);
    changed(clear, "active", [=] { gtk_widget_set_sensitive(row, !active(clear)); });
    if (!pl.changes.empty() || !pl.custom.empty())
        f.group(_("Scheduled actions"));
    for (auto& [height, command] : pl.custom)
        f.detail(decimal(height) + " mm", command);
    for (auto& [height, slot] : pl.changes)
        f.detail(decimal(height) + " mm", options.at(slot + 1));
    f.show(window(), _("Apply"), [=] {
        auto p = project();
        if (active(clear)) {
            p.plate().changes.clear();
            p.plate().custom.clear();
        } else if (index_of(row) >= custom) {
            auto text = index_of(row) == custom                   ? content(code) :
                        p.commands.count("template_custom_gcode") ? p.commands.at("template_custom_gcode") :
                                                                    profiles->value(p, "template_custom_gcode");
            if (text.empty())
                throw std::runtime_error(_("Enter a command or define a template in Output Settings."));
            set_layer_action(p, z, {}, text);
        } else {
            auto selection = index_of(row);
            set_layer_action(p, z, selection ? std::optional<unsigned>(selection - 1) : std::nullopt, {});
        }
        profiles->validate(p);
        edit(std::move(p));
        toast(index_of(row) >= custom && !active(clear) ? _("Review your commands in Output Settings before slicing") :
                                                          _("Slice again to review the changes"));
    });
}
void Window::bind_preview()
{
    auto live = GTK_CHECK_BUTTON(get("live"));
    changed(live, "active", [this, live] {
        if (gtk_check_button_get_active(live))
            sync_monitor();
        else
            live_job.reset();
    });
    fired(get("layers"), "value-changed", [this, live] {
        if (!syncing)
            gtk_check_button_set_active(live, false);
        update_layer();
    });
    changed(get("isolate"), "active", [this] { update_layer(); });
    action("slice-all", "<Control><Shift>Return", [this] { slice(true); });
    action("export-all", nullptr, [this] {
        path_dialog(
            _("Export Sliced Plates"), "",
            [this, batch = results](auto dir) {
                if (batch != results)
                    throw std::runtime_error(_("Slice again before exporting."));
                job(_("Exporting plates…"), [this, dir, batch] {
                    auto folder = dir / "Prints";
                    if (!fs::create_directory(folder))
                        throw std::runtime_error(_("Choose a folder without a Prints directory."));
                    for (auto& [i, item] : batch) {
                        auto name = "plate" + std::to_string(i + 1);
                        export_gcode(folder / (name + ".gcode"), *item);
                        if (item->package)
                            export_package(folder / (name + ".gcode.3mf"), *item);
                    }
                    return [this] { toast(_("Saved sliced plates in Prints")); };
                });
            },
            true);
    });
    action("process-copy", nullptr, [this] {
        path_dialog(_("Choose a Trusted Program"), "", [this, output = result](auto path) {
            Form f(_("Run Post-processing Program?"), 380);
            f.group(_("Check the program"), _("The program runs with your file and network permissions. It receives a temporary copy of "
                                              "the G-code to edit in place. Only run software you trust."));
            f.detail(_("Executable"), path.string());
            auto confirm = f.toggle(_("I trust this program"), false);
            f.show(window(), _("Run"), [this, output, path, confirm] {
                if (!active(confirm))
                    throw std::runtime_error(_("Review the executable first."));
                if (!output || output != result)
                    throw std::runtime_error(_("Slice again before post-processing."));
                job(_("Processing copy…"), [this, output, path] {
                    auto copy = std::make_shared<Result>(post_process(*output, path));
                    return [this, copy] {
                        Form review(_("Review Processed G-code"), 410);
                        review.group(_("Save a separate copy"), _("Processing may change printer commands. Check the saved file before "
                                                                  "printing. Your original preview and sliced 3MF stay unchanged."));
                        review.detail(_("Printer"), copy->machine);
                        review.detail(_("Layers"), std::to_string(copy->layers.size()));
                        review.show(window(), _("Save As…"), [this, copy] {
                            path_dialog(_("Save Processed Copy"), "processed.gcode", [this, copy](auto path) {
                                job(_("Exporting…"), [this, copy, path] {
                                    export_gcode(path, *copy);
                                    return [this, path] { inspect(path); };
                                });
                            });
                        });
                    };
                });
            });
        });
    });
    action("layer-action", nullptr, [this] { show_layer_tools(); });
    action("toolpaths", nullptr, [this] {
        if (!result)
            return;
        path_dialog(_("Export Extrusion Paths"), "paths.obj", [this, output = result](auto file) {
            if (output != result)
                throw std::runtime_error(_("Slice again before exporting."));
            job(_("Exporting paths…"), [this, output, file] {
                export_paths(file, *output);
                return [this] { toast(_("Toolpaths exported")); };
            });
        });
    });
    action("statistics", nullptr, [this] {
        Form f(_("Print Estimate"), 590);
        f.group(project().plate().name, result->machine);
        f.detail(_("Print time"), result->duration);
        f.detail(_("Total weight"), result->grams + " g");
        if (!result->weights.empty())
            f.detail(_("Weight by filament (g)"), result->weights);
        if (!result->cost.empty())
            f.detail(_("Estimated cost"), result->cost);
        if (!result->changes.empty())
            f.detail(_("Filament changes"), result->changes);
        f.group(_("Filament by feature"), _("Lengths from extrusion moves. Purge inside printer macros is excluded. The slicer’s weight "
                                            "estimate includes additional material."));
        for (auto& [slot, mm] : result->filament_mm) {
            auto        length = [&lengths = mm](int i) { return decimal(std::round(lengths[i] * .1) / 100) + " m"; };
            std::string text   = std::string(_("Model ")) + length(0) + "   ·   " + _("Support ") + length(1) + "   ·   " + _("Tower ") +
                               length(2);
            if (mm[3] > 0)
                text += "   ·   " + std::string(_("Purge ")) + length(3);
            f.detail(_("Slot ") + std::to_string(slot), text);
        }
        f.group(_("Extrusion time"), _("Estimated from path length and commanded speed. Excludes acceleration, travel and pauses."));
        unsigned i = 0;
        for (auto name : {_("Walls"), _("Infill"), _("Support"), _("Surfaces"), _("Other")})
            f.detail(name, decimal(std::round(result->seconds[i++])) + " s");
        f.show(window());
    });
    action("diagnostics", nullptr, [this] {
        Form f(_("Preview Options"), 620);
        f.group(_("Color"), _("Numeric views run from blue at the low end to red at the high end. Flow and time use commanded moves."));
        auto                     scheme = f.choice(_("Color by"),
                                                   {_("Feature"), _("Filament"), _("Speed · 0–300 mm/s"), _("Flow · 0–30 mm³/s"), _("Width · 0–0.8 mm"),
                                                    _("Layer height · 0–0.4 mm"), _("Extrusion time · 0–60 s per layer"), _("Temperature · 150–280 °C"),
                                                    _("Fan · 0–100%")},
                                                   view.scheme);
        std::vector<std::string> tools  = {_("All filaments")};
        for (unsigned i = 1; i <= profiles->slot_count(project()); i++)
            tools.push_back(_("Slot ") + std::to_string(i));
        auto filter = f.choice(_("Show"), tools, view.tool);
        f.group(_("Layer interval"), _("Use the main slider for the final layer. Single layer takes priority."));
        auto first = f.number(_("First layer"), 1, result->layers.size(), 1, view.start_layer);
        f.group(_("Features"));
        std::vector<GtkWidget*> rows;
        for (auto name : {_("Walls"), _("Infill"), _("Support"), _("Surfaces"), _("Other")})
            rows.push_back(f.toggle(name, view.features & (1 << rows.size())));
        f.group(_("Movement"), _("Seam markers show the start of outer walls."));
        for (auto name : {_("Travel · blue"), _("Retraction · red"), _("Unretraction · green"), _("Wipe · violet"), _("Seam · yellow")})
            rows.push_back(f.toggle(name, view.markers & (1 << (rows.size() - 5))));
        f.show(window(), _("Apply"), [=] {
            view.scheme   = index_of(scheme);
            view.tool     = index_of(filter);
            view.features = view.markers = 0;
            for (unsigned i = 0; i < 5; i++) {
                if (active(rows[i]))
                    view.features |= 1 << i;
                if (active(rows[i + 5]))
                    view.markers |= 1 << i;
            }
            view.start_layer = number(first);
            if (gtk_range_get_value(GTK_RANGE(get("layers"))) < view.start_layer)
                gtk_range_set_value(GTK_RANGE(get("layers")), view.start_layer);
            view.redraw();
            refresh();
        });
    });
    auto trace = [this](bool open) {
        gtk_widget_set_visible(widget("trace-bar"), open);
        view.move_limit = 0;
        trace_layer     = 0;
        refresh();
        gtk_widget_grab_focus(widget(open ? "moves" : "layers"));
    };
    action("trace", nullptr, [trace] { trace(true); });
    action("close-trace", nullptr, [trace] { trace(false); });
    fired(get("moves"), "value-changed", [this] {
        if (!syncing && trace_layer)
            update_layer();
    });
}

void Window::sync_live_layer(const Lan::Report* printing)
{
    auto        live   = GTK_CHECK_BUTTON(get("live"));
    const char* reason = nullptr;
    if (!result || !gtk_widget_get_visible(widget("layer-bar")) || !printing)
        reason = _("Follow the selected printer’s current layer during a print.");
    else if (!printing->matches(profiles->machine(project()).model) ||
             (printing->total.value_or(0) > 0 && *printing->total != result->layers.size()))
        reason = _("The printer model or layer count differs from this preview.");
    gtk_widget_set_sensitive(GTK_WIDGET(live), !reason);
    if (reason) {
        gtk_widget_set_tooltip_text(GTK_WIDGET(live), reason);
        gtk_check_button_set_active(live, false);
        return;
    }
    const double layer = printing->layer.value_or(0);
    const bool   ready = layer >= 1 && layer <= result->layers.size() && std::floor(layer) == layer;
    gtk_widget_set_tooltip_text(GTK_WIDGET(live), ready ? _("Follow the printer’s current layer. Move the slider to stop following.") :
                                                          _("Follow the next layer the printer reports."));
    if (!gtk_check_button_get_active(live))
        return;
    const auto job = printers.watch()->job_generation();
    if (live_job && *live_job != job) {
        gtk_check_button_set_active(live, false);
        return;
    }
    live_job = job;
    if (!ready)
        return;
    // Let the usual slider handler update the layer, height and trace without leaving Live.
    bool was_syncing = std::exchange(syncing, true);
    gtk_range_set_value(GTK_RANGE(get("layers")), layer);
    syncing = was_syncing;
}

void Window::trace_move(size_t layer)
{
    if (!gtk_widget_get_visible(widget("trace-bar")))
        return;
    size_t begin = layer > 1 ? result->layers[layer - 2].end : 0, end = result->layers[layer - 1].end;
    auto   slider = GTK_RANGE(get("moves"));
    if (trace_layer != layer) {
        trace_layer = 0;
        gtk_range_set_range(slider, 1, std::max<size_t>(2, end - begin));
        gtk_range_set_value(slider, std::max<size_t>(1, end - begin));
        gtk_widget_set_sensitive(GTK_WIDGET(slider), end > begin + 1);
        trace_layer = layer;
    }
    auto label = [&](auto id, const std::string& value) { gtk_label_set_text(GTK_LABEL(get(id)), value.c_str()); };
    if (end <= begin) {
        view.move_limit = 0;
        label("move-count", _("No extrusions"));
        label("move-code", "");
        label("move-position", "");
        return;
    }
    auto count      = std::min(end - begin, size_t(gtk_range_get_value(slider)));
    view.move_limit = begin + count;
    auto& p         = result->paths.at(view.move_limit - 1);
    label("move-count", std::to_string(count) + " / " + std::to_string(end - begin));
    label("move-position", "X " + decimal(p.end.x()) + "   Y " + decimal(p.end.y()) + "   Z " + decimal(p.end.z()) + " mm   ·   " +
                               decimal(p.speed) + " mm/s   ·   " + decimal(p.flow()) + " mm³/s");
    auto             line = result->gcode.substr(p.offset, std::min<size_t>(512, result->gcode.find('\n', p.offset) - p.offset));
    g_autofree char* text = g_utf8_make_valid(line.data(), line.size());
    label("move-code", text);
}

void Window::show_key(bool preview)
{
    gtk_widget_set_visible(widget("legend"), preview && view.scheme == 0);
    gtk_widget_set_visible(widget("scale-key"), preview && view.scheme != 0);
    if (!preview || !view.scheme)
        return;
    std::string legend;
    if (view.scheme == 1) {
        for (unsigned id = 1; id <= profiles->slot_count(project()); ++id) {
            if (view.tool && view.tool != id)
                continue;
            if (!legend.empty())
                legend += id == 5 ? "\n" : "   ";
            legend += "<span foreground=\"" + slot_color(project(), id) + "\">●</span>  " + std::to_string(id);
        }
    } else {
        const char* names[] = {_("Speed"), _("Flow"), _("Width"), _("Layer height"), _("Layer time"), _("Temperature"), _("Fan")};
        const char* max[]   = {"300 mm/s", "30 mm³/s", "0.8 mm", "0.4 mm", "60 s", "280 °C", "100%"};
        legend = std::string(names[view.scheme - 2]) + "   <span foreground=\"#296be6\">●</span> " + (view.scheme == 7 ? "150" : "0") +
                 "   <span foreground=\"#ff4a1f\">●</span> " + max[view.scheme - 2];
    }
    gtk_label_set_markup(GTK_LABEL(get("scale-text")), legend.c_str());
}
} // namespace SlicerKlein::Gnome
