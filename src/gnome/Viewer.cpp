// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "Forms.hpp"
#include <glib/gi18n.h>

namespace SlicerKlein::Gnome {
using namespace App;

// G-code from disk is only for inspection. It never replaces a project's exportable slice.
void Window::inspect(const fs::path& path, unsigned plate)
{
    if (!plate && g_ascii_strcasecmp(path.extension().c_str(), ".3mf") == 0) {
        job(_("Reading plates…"), [this, path] {
            auto ids = package_plates(path);
            return [this, path, ids] {
                if (ids.size() == 1) {
                    inspect(path, ids.front());
                    return;
                }
                Form f(_("Inspect Sliced Plate"), 290);
                f.group(display_name(path.filename()));
                std::vector<std::string> names;
                for (auto id : ids)
                    names.push_back(std::string(_("Plate")) + " " + std::to_string(id));
                auto plate = f.choice(_("Plate"), names);
                f.show(window(), _("Inspect"), [=] { inspect(path, ids.at(index_of(plate))); });
            };
        });
        return;
    }
    job(_("Reading G-code…"), [this, path, plate] {
        auto output = std::make_shared<Result>(
            g_ascii_strcasecmp(path.extension().c_str(), ".3mf") == 0 ? read_package(path, plate, false) : read_gcode(path, false));
        output->gcode.clear();
        output->gcode.shrink_to_fit();
        return [this, path, output, plate] {
            auto dialog = adw_dialog_new();
            adw_dialog_set_title(dialog, display_name(path.filename()).c_str());
            adw_dialog_set_content_width(dialog, 1024);
            adw_dialog_set_content_height(dialog, 760);
            auto toolbar = ADW_TOOLBAR_VIEW(adw_toolbar_view_new());
            adw_dialog_set_child(dialog, GTK_WIDGET(toolbar));
            auto header = adw_header_bar_new();
            adw_toolbar_view_add_top_bar(toolbar, header);
            auto reload = gtk_button_new_from_icon_name("view-refresh-symbolic");
            gtk_widget_set_tooltip_text(reload, _("Reload File"));
            adw_header_bar_pack_start(ADW_HEADER_BAR(header), reload);
            clicked(reload, [this, path, dialog, plate] {
                adw_dialog_close(dialog);
                inspect(path, plate);
            });
            auto export_button = gtk_button_new_with_label(_("Export OBJ…"));
            adw_header_bar_pack_end(ADW_HEADER_BAR(header), export_button);
            clicked(export_button, [this, output] {
                path_dialog(_("Export Extrusion Paths"), "toolpaths.obj", [this, output](auto file) {
                    job(_("Exporting paths…"), [this, output, file] {
                        export_paths(file, *output);
                        return [this] { toast(_("Toolpaths exported")); };
                    });
                });
            });
            auto area    = GTK_GL_AREA(gtk_gl_area_new());
            auto overlay = GTK_OVERLAY(gtk_overlay_new());
            auto guides  = gtk_drawing_area_new();
            gtk_widget_set_can_target(guides, false);
            gtk_overlay_set_child(overlay, GTK_WIDGET(area));
            gtk_overlay_add_overlay(overlay, guides);
            adw_toolbar_view_set_content(toolbar, GTK_WIDGET(overlay));
            auto scene = new Viewport(area);
            scene->copy_preferences(view);
            scene->attach_guides(GTK_DRAWING_AREA(guides));
            g_object_set_data_full(G_OBJECT(area), "viewport", scene, [](gpointer data) { delete static_cast<Viewport*>(data); });
            auto        match   = profiles->machines().find(output->machine);
            bool        known   = match != profiles->machines().end();
            const auto& machine = known ? match->second : profiles->machine(project());
            scene->show(Plate{}, machine.bed, output, machine.assets);
            scene->fit(true);

            auto info = known ? output->machine : std::string(_("Unknown printer · Showing current bed"));
            if (!output->duration.empty())
                info += "  ·  " + output->duration;
            if (!output->grams.empty())
                info += "  ·  " + output->grams + " g";
            auto caption = gtk_label_new(info.c_str());
            gtk_label_set_wrap(GTK_LABEL(caption), true);
            gtk_widget_add_css_class(caption, "caption");
            gtk_widget_set_margin_top(caption, 8);
            adw_toolbar_view_add_bottom_bar(toolbar, caption);
            auto bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
            gtk_widget_add_css_class(bar, "toolbar");
            adw_toolbar_view_add_bottom_bar(toolbar, bar);
            auto text = gtk_label_new("");
            gtk_box_append(GTK_BOX(bar), text);
            auto slider = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 1, std::max<size_t>(2, output->layers.size()), 1);
            gtk_range_set_round_digits(GTK_RANGE(slider), 0);
            gtk_range_set_value(GTK_RANGE(slider), output->layers.size());
            gtk_widget_set_sensitive(slider, output->layers.size() > 1);
            gtk_widget_set_hexpand(slider, true);
            gtk_box_append(GTK_BOX(bar), slider);
            auto single = gtk_check_button_new_with_label(_("Single layer"));
            gtk_box_append(GTK_BOX(bar), single);
            auto update = [scene, slider, single, output, text] {
                int n = gtk_range_get_value(GTK_RANGE(slider));
                scene->layer(n, gtk_check_button_get_active(GTK_CHECK_BUTTON(single)));
                auto s = std::string(_("Layer")) + " " + std::to_string(n) + " · " + decimal(output->layers.at(n - 1).z) + " mm";
                gtk_label_set_text(GTK_LABEL(text), s.c_str());
            };
            fired(slider, "value-changed", update);
            changed(single, "active", update);
            update();
            adw_dialog_present(dialog, GTK_WIDGET(window()));
        };
    });
}
} // namespace SlicerKlein::Gnome
