// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "Forms.hpp"
#include <algorithm>
#include <cmath>
#include <set>
#include <glib/gi18n.h>

namespace SlicerKlein::Gnome {
using namespace App;
namespace {
GtkWidget* group(GtkWidget* page, const char* title)
{
    auto box = adw_preferences_group_new();
    adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(box), title);
    adw_preferences_page_add(ADW_PREFERENCES_PAGE(page), ADW_PREFERENCES_GROUP(box));
    return box;
}

GtkWidget* append(GtkWidget* group, GtkWidget* row, const char* label)
{
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), label);
    adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), false);
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), row);
    return row;
}

GtkWidget* button(GtkWidget* group, const char* title, const char* action)
{
    auto b = gtk_button_new_with_label(title);
    gtk_actionable_set_action_name(GTK_ACTIONABLE(b), action);
    gtk_widget_set_margin_top(b, 10);
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), b);
    return b;
}

GtkWidget* combo(GtkWidget* group, const char* title, bool subtitle = false, bool search = false)
{
    auto row = ADW_COMBO_ROW(g_object_new(ADW_TYPE_COMBO_ROW, "accessible-role", GTK_ACCESSIBLE_ROLE_COMBO_BOX, nullptr));
    adw_combo_row_set_use_subtitle(row, subtitle);
    adw_combo_row_set_enable_search(row, search);
    return append(group, GTK_WIDGET(row), title);
}

void fill(GtkWidget* row, const std::vector<std::string>& labels, size_t index)
{
    auto combo    = ADW_COMBO_ROW(row);
    auto previous = adw_combo_row_get_model(combo);
    bool same     = previous && g_list_model_get_n_items(previous) == labels.size();
    if (same)
        for (size_t i = 0; i < labels.size(); ++i)
            if (labels[i] != gtk_string_list_get_string(GTK_STRING_LIST(previous), i)) {
                same = false;
                break;
            }
    if (!same) {
        g_autoptr(GtkStringList) list = gtk_string_list_new(nullptr);
        for (auto& label : labels)
            gtk_string_list_append(list, label.c_str());
        adw_combo_row_set_model(combo, G_LIST_MODEL(list));
    }
    if (adw_combo_row_get_selected(combo) != index)
        adw_combo_row_set_selected(combo, index);
}

GtkWidget* spin(GtkWidget* group, const char* title, double low, double high, double step, double value)
{
    auto row = adw_spin_row_new_with_range(low, high, step);
    adw_spin_row_set_numeric(ADW_SPIN_ROW(row), true);
    adw_spin_row_set_value(ADW_SPIN_ROW(row), value);
    return append(group, row, title);
}
GtkWidget* check(GtkWidget* group, const char* title, bool active)
{
    auto row  = append(group, adw_action_row_new(), title);
    auto tick = gtk_check_button_new();
    gtk_check_button_set_active(GTK_CHECK_BUTTON(tick), active);
    gtk_widget_set_valign(tick, GTK_ALIGN_CENTER);
    adw_action_row_add_suffix(ADW_ACTION_ROW(row), tick);
    adw_action_row_set_activatable_widget(ADW_ACTION_ROW(row), tick);
    gtk_widget_set_focusable(row, false);
    return tick;
}

std::string short_name(std::string name) { return name.substr(0, name.find(" @")); }

std::string plate_name(GtkWidget* entry)
{
    g_autofree char* text = g_strdup(gtk_editable_get_text(GTK_EDITABLE(entry)));
    return g_strstrip(text);
}
} // namespace

void Window::rename_plate()
{
    if (busy || project().plate().locked)
        return;
    auto dialog = ADW_ALERT_DIALOG(adw_alert_dialog_new(_("Rename Plate"), nullptr));
    auto entry  = gtk_entry_new();
    gtk_accessible_update_property(GTK_ACCESSIBLE(entry), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Plate name"), -1);
    gtk_editable_set_text(GTK_EDITABLE(entry), project().plate().name.c_str());
    gtk_entry_set_activates_default(GTK_ENTRY(entry), true);
    adw_alert_dialog_set_extra_child(dialog, entry);
    adw_alert_dialog_add_responses(dialog, "cancel", _("Cancel"), "rename", _("Rename"), nullptr);
    adw_alert_dialog_set_close_response(dialog, "cancel");
    adw_alert_dialog_set_default_response(dialog, "rename");
    adw_alert_dialog_set_response_appearance(dialog, "rename", ADW_RESPONSE_SUGGESTED);
    adw_alert_dialog_set_response_enabled(dialog, "rename", false);
    fired(entry, "changed", [this, entry, dialog] {
        auto name = plate_name(entry);
        adw_alert_dialog_set_response_enabled(dialog, "rename", !name.empty() && name != project().plate().name);
    });
    g_signal_connect(dialog, "response::rename", G_CALLBACK(+[](AdwAlertDialog* dialog, const char*, Window* self) {
                         auto name = plate_name(adw_alert_dialog_get_extra_child(dialog));
                         auto p    = self->project();
                         if (p.plate().locked || name.empty() || name == p.plate().name)
                             return;
                         p.plate().name = std::move(name);
                         self->edit(std::move(p));
                     }),
                     this);
    adw_dialog_set_focus(ADW_DIALOG(dialog), entry);
    adw_dialog_present(ADW_DIALOG(dialog), GTK_WIDGET(window()));
    gtk_editable_select_region(GTK_EDITABLE(entry), 0, -1);
}

void Window::setup()
{
    auto page          = widget("setup");
    auto machine_group = group(page, _("Printer"));
    volume             = gtk_label_new("");
    gtk_widget_add_css_class(volume, "caption");
    gtk_widget_add_css_class(volume, "dim-label");
    adw_preferences_group_set_header_suffix(ADW_PREFERENCES_GROUP(machine_group), volume);
    rows["machine"]  = combo(machine_group, _("Printer model"), false, true);
    rows["nozzle"]   = combo(machine_group, _("Nozzle"));
    auto material    = group(page, _("Material and Quality"));
    rows["filament"] = combo(material, _("Filament"), true, true);
    rows["process"]  = combo(material, _("Print profile"), true, true);
    help             = gtk_label_new("");
    gtk_widget_set_halign(help, GTK_ALIGN_START);
    gtk_label_set_wrap(GTK_LABEL(help), true);
    gtk_widget_set_margin_top(help, 8);
    gtk_widget_add_css_class(help, "caption");
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(material), help);
    button(material, _("Filament Slots…"), "win.slots");
    auto basics     = group(page, _("Print Options"));
    rows["density"] = spin(basics, _("Infill (%)"), 0, 100, 1, 0);
    rows["support"] = check(basics, _("Generate support"), false);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(rows["density"]), _("Fills the inside of the model"));
    adw_action_row_set_subtitle(ADW_ACTION_ROW(gtk_widget_get_ancestor(rows["support"], ADW_TYPE_ACTION_ROW)),
                                _("Holds up overhangs during printing"));
    button(basics, _("Advanced Settings…"), "win.advanced");
    auto reset = gtk_button_new_from_icon_name("edit-undo-symbolic");
    gtk_widget_set_tooltip_text(reset, _("Restore Profile Settings"));
    gtk_widget_add_css_class(reset, "flat");
    gtk_actionable_set_action_name(GTK_ACTIONABLE(reset), "win.reset");
    adw_preferences_group_set_header_suffix(ADW_PREFERENCES_GROUP(basics), reset);
    for (std::string key : {"machine", "nozzle", "process", "filament"}) {
        changed(rows[key], "selected", [this, key] {
            if (syncing)
                return;
            auto index = adw_combo_row_get_selected(ADW_COMBO_ROW(rows[key]));
            if (index >= values[key].size())
                return;
            auto value = values[key][index];
            auto p     = project();
            if (key == "machine" || key == "nozzle") {
                std::string target = value;
                if (key == "machine") {
                    for (auto& [name, m] : profiles->machines())
                        if (m.model == value && (target == value || m.nozzle == "0.4"))
                            target = name;
                }
                auto old_bed  = profiles->machine(p).bed;
                auto defaults = profiles->defaults(target);
                p.materials.clear();
                p.commands.clear();
                p.commands_approved = false;
                p.machine           = target;
                p.process           = defaults.process;
                p.filament          = defaults.filament;
                p.overrides.clear();
                auto bed = profiles->machine(p).bed;
                if (old_bed != bed)
                    for (auto& plate : p.plates)
                        if (!plate.locked)
                            plate.arrange(bed);
            } else if (key == "filament") {
                p.filament = value;
                for (auto it = p.overrides.begin(); it != p.overrides.end();)
                    if (Profiles::material_field(it->first))
                        it = p.overrides.erase(it);
                    else
                        ++it;
            } else {
                p.process = value;
                for (auto it = p.overrides.begin(); it != p.overrides.end();)
                    if (!Profiles::material_field(it->first) && it->first.rfind("machine_max_", 0) != 0)
                        it = p.overrides.erase(it);
                    else
                        ++it;
            }
            auto removed = profiles->adapt_settings(p, project());
            if (!removed.empty()) {
                refresh();
                Form f(_("Change Print Setup?"), 450);
                f.group(_("Review changes"), _("These settings are incompatible with the new setup. Changing the setup removes them across "
                                               "the project. Undo restores the previous setup."));
                for (auto& line : removed)
                    f.detail(line, "");
                f.show(window(), _("Change Setup"), [this, p = std::move(p)]() mutable { edit(std::move(p)); });
            } else
                edit(std::move(p));
        });
    }
    changed(rows["density"], "value", [this] {
        if (syncing)
            return;
        auto p                               = project();
        p.overrides["sparse_infill_density"] = decimal(adw_spin_row_get_value(ADW_SPIN_ROW(rows["density"])));
        edit(std::move(p));
    });
    changed(rows["support"], "active", [this] {
        if (syncing)
            return;
        auto p                        = project();
        p.overrides["enable_support"] = gtk_check_button_get_active(GTK_CHECK_BUTTON(rows["support"])) ? "1" : "0";
        edit(std::move(p));
    });

    page         = widget("models");
    auto plate   = group(page, _("Build Plate"));
    auto name    = GTK_WIDGET(g_object_new(ADW_TYPE_ACTION_ROW, "accessible-role", GTK_ACCESSIBLE_ROLE_BUTTON, nullptr));
    rows["name"] = append(plate, name, _("Plate name"));
    adw_action_row_set_subtitle_lines(ADW_ACTION_ROW(name), 1);
    adw_action_row_add_suffix(ADW_ACTION_ROW(name), gtk_image_new_from_icon_name("document-edit-symbolic"));
    gtk_widget_set_tooltip_text(name, _("Rename Plate"));
    gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(name), true);
    fired(name, "activated", [this] { rename_plate(); });
    rows["part"] = combo(plate, _("Selected model"), true);
    changed(rows["part"], "selected", [this] {
        if (syncing)
            return;
        auto id = adw_combo_row_get_selected(ADW_COMBO_ROW(rows["part"]));
        if (id < project().plate().parts.size())
            select(id);
    });
    rows["slot"] = combo(plate, _("Filament slot"));
    fill(rows["slot"], {"1", "2", "3", "4", "5", "6", "7", "8"}, 0);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(rows["slot"]), _("Match the color to your loaded PLA"));
    changed(rows["slot"], "selected", [this] {
        if (syncing)
            return;
        auto p = project();
        if (p.plate().selection() && !p.plate().locked) {
            for (size_t i = 0; i < p.plate().parts.size(); ++i)
                if (p.plate().includes(i))
                    p.plate().parts[i].slot = 1 + adw_combo_row_get_selected(ADW_COMBO_ROW(rows["slot"]));
            edit(std::move(p));
        }
    });
    model_size = gtk_label_new("");
    gtk_widget_set_halign(model_size, GTK_ALIGN_START);
    gtk_widget_set_margin_top(model_size, 8);
    gtk_widget_add_css_class(model_size, "caption");
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(plate), model_size);
    button(plate, _("Models on This Plate…"), "win.organize");
    model_tools = group(page, _("Transform"));
    auto center = gtk_button_new_with_label(_("Center on Plate"));
    gtk_actionable_set_action_name(GTK_ACTIONABLE(center), "win.center");
    gtk_widget_add_css_class(center, "flat");
    adw_preferences_group_set_header_suffix(ADW_PREFERENCES_GROUP(model_tools), center);
    auto positions = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_set_homogeneous(GTK_BOX(positions), true);
    gtk_widget_set_margin_top(positions, 10);
    auto place_button = [&](const char* label, const char* action, const char* tip) {
        auto b = gtk_button_new_with_label(label);
        gtk_actionable_set_action_name(GTK_ACTIONABLE(b), action);
        gtk_widget_set_tooltip_text(b, tip);
        gtk_box_append(GTK_BOX(positions), b);
    };
    place_button(_("Drop to Bed"), "win.drop-bed", _("Lower the selection to the bed without moving it sideways"));
    place_button(_("Place on Model…"), "win.place-on", _("Select one model to place on another printable model"));
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(model_tools), positions);
    rows["x"] = spin(model_tools, _("Center X (mm)"), -1000, 1000, .1, 0);
    rows["y"] = spin(model_tools, _("Center Y (mm)"), -1000, 1000, .1, 0);
    rows["z"] = spin(model_tools, _("Bottom Z (mm)"), 0, 1000, .1, 0);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(rows["z"]), _("Height above the bed"));
    for (auto key : {"x", "y", "z"})
        adw_spin_row_set_digits(ADW_SPIN_ROW(rows[key]), 2);
    auto orientation    = group(page, _("Scale and Rotation"));
    rows["orientation"] = orientation;
    rows["scale"]       = spin(orientation, _("Scale (%)"), 1, 10000, 1, 100);
    rows["rx"]          = spin(orientation, _("Rotate X (°)"), -360, 360, 1, 0);
    rows["ry"]          = spin(orientation, _("Rotate Y (°)"), -360, 360, 1, 0);
    rows["rz"]          = spin(orientation, _("Rotate Z (°)"), -360, 360, 1, 0);
    for (std::string key : {"x", "y", "z", "scale", "rx", "ry", "rz"}) {
        changed(rows[key], "value", [this, key] {
            if (syncing || busy || project().plate().locked)
                return;
            auto  p    = project();
            auto* part = p.plate().selection();
            if (!part)
                return;
            float v = adw_spin_row_get_value(ADW_SPIN_ROW(rows[key]));
            if (key == "scale")
                part->scale = v / 100.f;
            else if (key[0] == 'r')
                part->rotation[key[1] - 'x'] = v;
            else {
                int   axis     = key[0] - 'x';
                float previous = part->position[axis];
                p.plate().move_selection(Vec::Unit(axis) * (v - previous));
                if (part->position[axis] == previous) {
                    refresh();
                    return;
                }
            }
            edit(std::move(p));
        });
    }
    changed(get("panel"), "active", [this] {
        gtk_stack_set_visible_child(GTK_STACK(get("panels")),
                                    widget(adw_toggle_group_get_active(ADW_TOGGLE_GROUP(get("panel"))) ? "models" : "setup"));
    });
}

void Window::sync_settings()
{
    auto& p   = project();
    auto& m   = profiles->machine(p);
    auto  set = [&](std::string key, std::vector<std::string> items, const std::string& selection, auto display) {
        values[key]  = items;
        size_t index = std::find(items.begin(), items.end(), selection) - items.begin();
        for (auto& item : items)
            item = display(item);
        fill(rows[key], items, index);
    };
    std::set<std::string>    models;
    std::vector<std::string> nozzles;
    for (auto& [key, printer] : profiles->machines()) {
        models.insert(printer.model);
        if (printer.model == m.model)
            nozzles.push_back(key);
    }
    std::sort(nozzles.begin(), nozzles.end(), [&](auto& a, auto& b) {
        return std::stod(profiles->machines().at(a).nozzle) < std::stod(profiles->machines().at(b).nozzle);
    });
    set("machine", {models.begin(), models.end()}, m.model, [](auto& s) { return s.substr(s.find(' ') + 1); });
    set("nozzle", nozzles, p.machine, [&](auto& s) { return profiles->machines().at(s).nozzle + " mm"; });
    set("filament", m.filaments, p.filament, short_name);
    set("process", m.processes, p.process, short_name);
    auto dimensions = [](Vec v) {
        return decimal(std::round(v.x() * 10) / 10) + " × " + decimal(std::round(v.y() * 10) / 10) + " × " +
               decimal(std::round(v.z() * 10) / 10) + " mm";
    };
    gtk_label_set_text(GTK_LABEL(volume), dimensions(m.bed).c_str());
    gtk_label_set_text(GTK_LABEL(get("bed-size")), (m.model + "  ·  " + m.nozzle + " mm").c_str());
    auto        height = profiles->value(p, "layer_height");
    std::string advice = std::stod(height) < std::stod(m.nozzle) * 0.45 ? _("Fine layers for more detail") :
                         std::stod(height) > std::stod(m.nozzle) * 0.55 ? _("Thicker layers for faster prints") :
                                                                          _("Balanced detail and print time");
    gtk_label_set_text(GTK_LABEL(help), (height + " mm  ·  " + advice).c_str());
    adw_spin_row_set_value(ADW_SPIN_ROW(rows["density"]), std::stod(profiles->value(p, "sparse_infill_density")));
    gtk_check_button_set_active(GTK_CHECK_BUTTON(rows["support"]), profiles->value(p, "enable_support") == "1");
    auto& plate = p.plate();
    adw_action_row_set_subtitle(ADW_ACTION_ROW(rows["name"]), plate.name.c_str());
    std::vector<std::string> names;
    for (auto& part : plate.parts)
        names.push_back(plate.parts.size() == 1 ? part.name : std::to_string(names.size() + 1) + " · " + part.name);
    fill(rows["part"], names, plate.selected < 0 ? GTK_INVALID_LIST_POSITION : unsigned(plate.selected));
    bool selected = plate.selected >= 0;
    gtk_widget_set_visible(rows["part"], !plate.parts.empty());
    for (auto* w : {model_tools, model_size, rows["orientation"]})
        gtk_widget_set_visible(w, selected);
    gtk_widget_set_visible(rows["slot"], selected && profiles->supports_slots(p));
    if (!selected)
        return;
    auto& part = plate.parts.at(plate.selected);
    adw_combo_row_set_selected(ADW_COMBO_ROW(rows["slot"]), part.slot - 1);
    gtk_label_set_text(GTK_LABEL(model_size), dimensions(part.bounds().sizes()).c_str());
    auto update = [&](const char* key, double v) { adw_spin_row_set_value(ADW_SPIN_ROW(rows[key]), v); };
    update("scale", part.scale * 100);
    update("x", part.position.x());
    update("y", part.position.y());
    update("z", part.position.z());
    update("rx", part.rotation.x());
    update("ry", part.rotation.y());
    update("rz", part.rotation.z());
}

void Window::advanced()
{
    auto dialog = adw_dialog_new();
    adw_dialog_set_title(dialog, _("Advanced Settings"));
    adw_dialog_set_content_width(dialog, 550);
    adw_dialog_set_content_height(dialog, 720);
    auto toolbar = ADW_TOOLBAR_VIEW(adw_toolbar_view_new());
    adw_dialog_set_child(dialog, GTK_WIDGET(toolbar));
    auto header = ADW_HEADER_BAR(adw_header_bar_new());
    adw_toolbar_view_add_top_bar(toolbar, GTK_WIDGET(header));
    auto apply = gtk_button_new_with_label(_("Apply"));
    gtk_widget_add_css_class(apply, "suggested-action");
    adw_header_bar_pack_end(header, apply);
    auto search = gtk_search_entry_new();
    gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(search), _("Search settings"));
    gtk_widget_set_margin_start(search, 16);
    gtk_widget_set_margin_end(search, 16);
    gtk_widget_set_margin_bottom(search, 8);
    adw_toolbar_view_add_top_bar(toolbar, search);
    auto page = adw_preferences_page_new();
    adw_toolbar_view_set_content(toolbar, page);
    auto draft = std::make_shared<Project>(project());
    auto base  = project();
    base.overrides.clear();
    struct Item
    {
        Field      field;
        GtkWidget *control, *row, *section;
    };
    std::vector<Item>                 items;
    std::map<std::string, GtkWidget*> sections;
    for (auto& field : profiles->fields(*draft)) {
        auto& box = sections[field.group];
        if (!box)
            box = group(page, _(field.group.c_str()));
        auto value = profiles->value(*draft, field.key);
        auto set   = [draft, key = field.key, initial = profiles->value(base, field.key)](std::string s) {
            if (initial == s)
                draft->overrides.erase(key);
            else
                draft->overrides[key] = std::move(s);
        };
        GtkWidget* control;
        auto       title = _(field.label.c_str());
        if (!field.options.empty()) {
            control = combo(box, title, false, field.options.size() > 6);
            std::vector<std::string> labels;
            size_t                   index = 0;
            for (auto& [key, label] : field.options) {
                if (key == value)
                    index = labels.size();
                labels.push_back(_(label.c_str()));
            }
            fill(control, labels, index);
            changed(control, "selected", [control, field, set] {
                auto index = adw_combo_row_get_selected(ADW_COMBO_ROW(control));
                if (index < field.options.size())
                    set(field.options[index].first);
            });
        } else if (field.boolean()) {
            control = check(box, title, value == "1");
            changed(control, "active", [control, set] { set(gtk_check_button_get_active(GTK_CHECK_BUTTON(control)) ? "1" : "0"); });
        } else {
            control = spin(box, title, field.minimum, field.maximum, field.step, std::stod(value));
            changed(control, "value", [control, set] { set(decimal(adw_spin_row_get_value(ADW_SPIN_ROW(control)))); });
        }
        auto row = field.boolean() ? gtk_widget_get_ancestor(control, ADW_TYPE_ACTION_ROW) : control;
        adw_action_row_set_subtitle(ADW_ACTION_ROW(row), _(field.tip.c_str()));
        items.push_back({field, control, row, box});
    }
    auto none   = group(page, _("No matching settings"));
    auto filter = [this, search, items, draft, sections, none] {
        auto                 query = gtk_editable_get_text(GTK_EDITABLE(search));
        bool                 any   = false;
        std::set<GtkWidget*> visible;
        for (auto& item : items) {
            auto&       f     = item.field;
            std::string words = std::string(_(f.label.c_str())) + " " + _(f.group.c_str()) + " " + f.key;
            bool        match = !*query || g_str_match_string(query, words.c_str(), true);
            gtk_widget_set_visible(item.row, match);
            if (match) {
                visible.insert(item.section);
                any = true;
            }
            bool on = true;
            if (f.key == "detect_thin_wall")
                on = profiles->value(*draft, "wall_generator") == "classic";
            if (f.key == "brim_width")
                on = profiles->value(*draft, "brim_type") != "no_brim";
            if (f.group == "Support")
                on = profiles->value(*draft, "enable_support") == "1";
            if (f.key == "sparse_infill_pattern") {
                auto density = profiles->value(*draft, "sparse_infill_density");
                on           = density != "0" && density != "100";
            }
            gtk_widget_set_sensitive(item.row, on);
        }
        for (auto& [name, box] : sections)
            gtk_widget_set_visible(box, visible.count(box) > 0);
        gtk_widget_set_visible(none, !any);
    };
    for (auto& item : items) {
        if (item.field.key == "brim_type" || item.field.key == "wall_generator")
            changed(item.control, "selected", filter);
        if (item.field.key == "enable_support")
            changed(item.control, "active", filter);
        if (item.field.key == "sparse_infill_density")
            changed(item.control, "value", filter);
    }
    fired(search, "changed", filter);
    filter();
    clicked(apply, [this, items, draft, dialog] {
        for (auto& item : items)
            if (ADW_IS_SPIN_ROW(item.control))
                adw_spin_row_update(ADW_SPIN_ROW(item.control));
        try {
            profiles->validate(*draft);
            if (draft->overrides != project().overrides)
                edit(*draft);
            adw_dialog_close(dialog);
        } catch (const std::exception& e) {
            info(_("Check your settings"), e.what());
        }
    });
    adw_dialog_set_default_widget(dialog, apply);
    adw_dialog_set_focus(dialog, search);
    adw_dialog_present(dialog, GTK_WIDGET(window()));
}
} // namespace SlicerKlein::Gnome
