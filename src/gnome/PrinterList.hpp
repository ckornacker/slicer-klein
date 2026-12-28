// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "PrinterMonitor.hpp"

namespace SlicerKlein::Gnome {
// Only the selected printer has a watch. The other rows show the last
// observation from this window, never a session usable for commands.
class PrinterList
{
public:
    using Clock = PrinterMonitor::Clock;
    void bind(GtkListBox* list, std::function<void(App::Lan::Device)> select);
    void replace(const App::Lan::Reports& reports);
    void remember(const App::Lan::Report& report, Clock::time_point sampled = Clock::now());
    void show(const std::string& model, const PrinterMonitor* monitor, const App::Lan::Report& saved, const std::string& addresses);
    void update(const PrinterMonitor& monitor);
    void forget(const App::Lan::Device& device);

private:
    enum class Source { Saved, Checked, Live, Lost };
    struct Sample
    {
        App::Lan::Report  report;
        Clock::time_point sampled;
    };
    struct Row
    {
        App::Lan::Device   device;
        AdwPreferencesRow* widget;
        GtkLabel *         name, *state, *identity, *temperatures, *metadata;
        void               render(const App::Lan::Report& report, Source source, Clock::time_point sampled = {}) const;
    };
    GtkListBox*                           list = nullptr;
    std::function<void(App::Lan::Device)> select;
    std::vector<Sample>                   samples;
    std::vector<Row>                      rows;
};
} // namespace SlicerKlein::Gnome
