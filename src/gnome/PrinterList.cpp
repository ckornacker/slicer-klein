// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "PrinterList.hpp"
#include <glib/gi18n.h>
#include <algorithm>
#include <set>

namespace SlicerKlein::Gnome {
using namespace App::Lan;

namespace {
GtkLabel* line(GtkBox* box, const char* style)
{
    auto label = GTK_LABEL(gtk_label_new(nullptr));
    gtk_label_set_xalign(label, 0);
    gtk_label_set_wrap(label, true);
    gtk_label_set_wrap_mode(label, PANGO_WRAP_WORD_CHAR);
    gtk_widget_add_css_class(GTK_WIDGET(label), style);
    gtk_box_append(box, GTK_WIDGET(label));
    return label;
}

std::string checked_at(PrinterList::Clock::time_point sampled)
{
    using namespace std::chrono;
    auto elapsed                 = duration_cast<microseconds>(PrinterList::Clock::now() - sampled).count();
    g_autoptr(GDateTime) now     = g_date_time_new_now_local();
    g_autoptr(GDateTime) checked = g_date_time_add(now, -elapsed);
    bool today                   = g_date_time_get_day_of_year(checked) == g_date_time_get_day_of_year(now) &&
                 g_date_time_get_year(checked) == g_date_time_get_year(now);
    g_autofree char* time = g_date_time_format(checked, today ? "%H:%M" : "%x %H:%M");
    g_autofree char* text = g_strdup_printf(_("Checked %s"), time);
    return text;
}
} // namespace

void PrinterList::bind(GtkListBox* box, std::function<void(Device)> activate)
{
    list   = box;
    select = std::move(activate);
    g_signal_connect(list, "row-activated", G_CALLBACK(+[](GtkListBox*, GtkListBoxRow* row, PrinterList* self) {
                         auto index = gtk_list_box_row_get_index(row);
                         if (index >= 0 && static_cast<size_t>(index) < self->rows.size() && gtk_widget_is_sensitive(GTK_WIDGET(row)))
                             self->select(self->rows[index].device);
                     }),
                     this);
}

void PrinterList::replace(const Reports& reports)
{
    samples.clear();
    for (const auto& report : reports)
        remember(report);
}

void PrinterList::remember(const Report& report, Clock::time_point sampled)
{
    auto it = std::find_if(samples.begin(), samples.end(),
                           [&](const Sample& s) { return s.report.device.address == report.device.address; });
    if (it == samples.end())
        samples.push_back({report, sampled});
    else if (it->sampled < sampled)
        *it = {report, sampled};
}

void PrinterList::forget(const Device& device)
{
    samples.erase(std::remove_if(samples.begin(), samples.end(),
                                 [&](const Sample& s) {
                                     return s.report.device.address == device.address && s.report.device.fingerprint == device.fingerprint;
                                 }),
                  samples.end());
}

void PrinterList::Row::render(const Report& report, Source source, Clock::time_point sampled) const
{
    auto set = [](GtkLabel* field, const std::string& text) {
        gtk_label_set_text(field, text.c_str());
        gtk_widget_set_visible(GTK_WIDGET(field), !text.empty());
    };
    auto title = report.name.empty() ? report.model : report.name;
    set(name, title.empty() ? device.address : title);
    adw_preferences_row_set_title(widget, gtk_label_get_text(name));
    auto model = report.model.empty() || report.model == title ? "" : report.model + "  ·  ";
    set(identity, title.empty() ? "" : model + device.address);
    PrinterSummary summary(report);
    bool           readings = source == Source::Live || (source == Source::Checked && PrinterSummary::reachable(report));
    set(state, source == Source::Lost ? _("Connection Lost") : source == Source::Saved ? _("Not connected") : summary.availability);
    gtk_widget_remove_css_class(GTK_WIDGET(state), "accent");
    gtk_widget_remove_css_class(GTK_WIDGET(state), "error");
    if (source == Source::Lost || (readings && report.error))
        gtk_widget_add_css_class(GTK_WIDGET(state), "error");
    else if (source == Source::Live)
        gtk_widget_add_css_class(GTK_WIDGET(state), "accent");
    set(temperatures, readings ? std::string(_("Nozzle")) + "  " + summary.nozzle + "     " + _("Bed") + "  " + summary.bed : "");
    std::string origin;
    if (source == Source::Live)
        origin = _("Live");
    else if (source == Source::Checked)
        origin = checked_at(sampled);
    if (readings && !report.firmware.empty())
        origin += "  ·  " + std::string(_("Firmware")) + " " + report.firmware;
    set(metadata, origin);
}

void PrinterList::show(const std::string& model, const PrinterMonitor* monitor, const Report& saved, const std::string& addresses)
{
    rows.clear();
    gtk_list_box_remove_all(list);
    std::set<std::string> seen;
    auto                  add = [&](const Report& report, Source source, Clock::time_point sampled = {}) {
        const auto& device = report.device;
        if (device.address.empty() || !seen.insert(device.address).second)
            return;
        bool reachable = PrinterSummary::reachable(report);
        bool mismatch  = reachable && !report.matches(model);
        bool available = source == Source::Saved || source == Source::Lost || (reachable && !mismatch);
        auto row       = ADW_PREFERENCES_ROW(adw_preferences_row_new());
        adw_preferences_row_set_use_markup(row, false);
        auto box = GTK_BOX(gtk_box_new(GTK_ORIENTATION_VERTICAL, 2));
        gtk_widget_set_margin_top(GTK_WIDGET(box), 9);
        gtk_widget_set_margin_bottom(GTK_WIDGET(box), 9);
        gtk_widget_set_margin_start(GTK_WIDGET(box), 12);
        gtk_widget_set_margin_end(GTK_WIDGET(box), 12);
        auto top = GTK_BOX(gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6));
        gtk_box_append(box, GTK_WIDGET(top));
        if (source == Source::Live || source == Source::Lost) {
            auto mark = gtk_image_new_from_icon_name("object-select-symbolic");
            gtk_widget_add_css_class(mark, "accent");
            gtk_box_append(top, mark);
            gtk_accessible_update_state(GTK_ACCESSIBLE(row), GTK_ACCESSIBLE_STATE_SELECTED, true, -1);
        }
        auto name = line(top, "heading");
        gtk_widget_set_hexpand(GTK_WIDGET(name), true);
        gtk_label_set_lines(name, 1);
        gtk_label_set_ellipsize(name, PANGO_ELLIPSIZE_END);
        auto status = line(top, "heading");
        gtk_label_set_xalign(status, 1);
        auto identity     = line(box, "caption");
        auto temperatures = line(box, "numeric");
        auto metadata     = line(box, "caption");
        if (available)
            for (auto secondary : {identity, metadata})
                gtk_widget_add_css_class(GTK_WIDGET(secondary), "dim-label");
        if (mismatch)
            gtk_label_set_text(line(box, "warning"), _("Wrong model"));
        rows.push_back({device, row, name, status, identity, temperatures, metadata});
        rows.back().render(report, source, sampled);
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), GTK_WIDGET(box));
        gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), true);
        gtk_widget_set_sensitive(GTK_WIDGET(row), available);
        gtk_list_box_append(list, GTK_WIDGET(row));
    };
    if (monitor)
        add(monitor->current(), monitor->connected() ? Source::Live : Source::Lost);
    for (const auto& sample : samples)
        add(sample.report, Source::Checked, sample.sampled);
    add(saved, Source::Saved);
    if (!addresses.empty())
        for (const auto& address : App::Lan::addresses(addresses)) {
            Report configured;
            configured.device.address = address;
            add(configured, Source::Saved);
        }
}

// Update the existing row so incoming reports never reset scroll or keyboard focus.
void PrinterList::update(const PrinterMonitor& monitor)
{
    const auto& report = monitor.current();
    if (monitor.connected())
        remember(report, monitor.updated());
    else
        forget(report.device);
    if (!gtk_widget_get_mapped(GTK_WIDGET(list)) || rows.empty())
        return;
    auto& first = rows.front();
    if (first.device.address == report.device.address && first.device.fingerprint == report.device.fingerprint)
        first.render(report, monitor.connected() ? Source::Live : Source::Lost);
}
} // namespace SlicerKlein::Gnome
