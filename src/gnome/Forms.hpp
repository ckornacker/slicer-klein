// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Window.hpp"
#include <glib/gi18n.h>
#include <stdexcept>
namespace SlicerKlein::Gnome {
// Each editor owns its controls through the dialog. Read values only when the user confirms.
class Form
{
    // Group labels parse markup. Model, plate and printer names are plain text.
    static std::string plain(const std::string& text)
    {
        g_autofree char* escaped = g_markup_escape_text(text.c_str(), -1);
        return escaped;
    }

public:
    GtkWidget*           page    = adw_preferences_page_new();
    AdwDialog*           dialog  = adw_dialog_new();
    AdwPreferencesGroup* section = nullptr;
    AdwHeaderBar*        header  = ADW_HEADER_BAR(adw_header_bar_new());
    Form(const char* title, int height = 470)
    {
        adw_dialog_set_title(dialog, title);
        adw_dialog_set_content_width(dialog, 500);
        adw_dialog_set_content_height(dialog, height);
        auto toolbar = ADW_TOOLBAR_VIEW(adw_toolbar_view_new());
        adw_toolbar_view_add_top_bar(toolbar, GTK_WIDGET(header));
        adw_toolbar_view_set_content(toolbar, page);
        adw_dialog_set_child(dialog, GTK_WIDGET(toolbar));
    }
    void group(const std::string& title, const std::string& description = {})
    {
        section = ADW_PREFERENCES_GROUP(adw_preferences_group_new());
        adw_preferences_group_set_title(section, plain(title).c_str());
        adw_preferences_group_set_description(section, plain(description).c_str());
        adw_preferences_page_add(ADW_PREFERENCES_PAGE(page), section);
    }
    GtkWidget* add(GtkWidget* row, const std::string& title)
    {
        adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), false);
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title.c_str());
        adw_preferences_group_add(section, row);
        return row;
    }
    GtkWidget* text(const std::string& title, const std::string& value)
    {
        auto row = add(adw_entry_row_new(), title);
        gtk_editable_set_text(GTK_EDITABLE(row), value.c_str());
        return row;
    }
    GtkWidget* code(const std::string& value)
    {
        auto scroll = gtk_scrolled_window_new();
        gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(scroll), 155);
        gtk_widget_add_css_class(scroll, "card");
        auto text = gtk_text_view_new();
        gtk_text_view_set_monospace(GTK_TEXT_VIEW(text), true);
        gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(text), GTK_WRAP_WORD_CHAR);
        gtk_text_view_set_right_margin(GTK_TEXT_VIEW(text), 10);
        gtk_text_view_set_left_margin(GTK_TEXT_VIEW(text), 10);
        gtk_text_view_set_top_margin(GTK_TEXT_VIEW(text), 8);
        gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(text)), value.data(), value.size());
        gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), text);
        adw_preferences_group_add(section, scroll);
        return text;
    }
    GtkWidget* number(const std::string& title, double min, double max, double step, double value)
    {
        auto row = add(adw_spin_row_new_with_range(min, max, step), title);
        adw_spin_row_set_numeric(ADW_SPIN_ROW(row), true);
        adw_spin_row_set_value(ADW_SPIN_ROW(row), value);
        return row;
    }
    GtkWidget* toggle(const std::string& title, bool value)
    {
        auto row = add(adw_switch_row_new(), title);
        adw_switch_row_set_active(ADW_SWITCH_ROW(row), value);
        return row;
    }
    GtkWidget* choice(const std::string& title, const std::vector<std::string>& labels, unsigned value = 0)
    {
        auto row = add(GTK_WIDGET(g_object_new(ADW_TYPE_COMBO_ROW, "accessible-role", GTK_ACCESSIBLE_ROLE_COMBO_BOX, nullptr)), title);
        g_autoptr(GtkStringList) list = gtk_string_list_new(nullptr);
        for (auto& s : labels)
            gtk_string_list_append(list, s.c_str());
        adw_combo_row_set_enable_search(ADW_COMBO_ROW(row), labels.size() > 8);
        adw_combo_row_set_use_subtitle(ADW_COMBO_ROW(row), true);
        adw_combo_row_set_model(ADW_COMBO_ROW(row), G_LIST_MODEL(list));
        adw_combo_row_set_selected(ADW_COMBO_ROW(row), value);
        return row;
    }
    GtkWidget* detail(const std::string& title, const std::string& note)
    {
        auto row = add(adw_action_row_new(), title);
        adw_action_row_set_subtitle(ADW_ACTION_ROW(row), note.c_str());
        return row;
    }
    void show(GtkWindow* parent, const char* label = nullptr, Action fn = {})
    {
        if (label) {
            auto apply = gtk_button_new_with_label(label);
            gtk_widget_add_css_class(apply, "suggested-action");
            adw_header_bar_pack_end(header, apply);
            adw_dialog_set_default_widget(dialog, apply);
            clicked(apply, [fn, dialog = dialog, parent] {
                try {
                    fn();
                    adw_dialog_close(dialog);
                } catch (const std::exception& e) {
                    auto error = adw_alert_dialog_new(_("Check Your Choices"), e.what());
                    adw_alert_dialog_add_response(ADW_ALERT_DIALOG(error), "close", _("Close"));
                    adw_dialog_present(error, GTK_WIDGET(parent));
                }
            });
        }
        adw_dialog_present(dialog, GTK_WIDGET(parent));
    }
};
inline std::string code_text(GtkWidget* view)
{
    auto        buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
    GtkTextIter start, end;
    gtk_text_buffer_get_bounds(buffer, &start, &end);
    g_autofree char* text = gtk_text_buffer_get_text(buffer, &start, &end, false);
    return text;
}
inline double number(GtkWidget* w)
{
    adw_spin_row_update(ADW_SPIN_ROW(w));
    return adw_spin_row_get_value(ADW_SPIN_ROW(w));
}
inline unsigned    index_of(GtkWidget* w) { return adw_combo_row_get_selected(ADW_COMBO_ROW(w)); }
inline bool        active(GtkWidget* w) { return adw_switch_row_get_active(ADW_SWITCH_ROW(w)); }
inline std::string content(GtkWidget* w) { return gtk_editable_get_text(GTK_EDITABLE(w)); }
} // namespace SlicerKlein::Gnome
