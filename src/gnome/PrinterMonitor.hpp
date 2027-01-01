// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "application/lan/PrinterService.hpp"
#include <adwaita.h>
#include <chrono>

namespace SlicerKlein::Gnome {
inline bool camera_size_supported(int width, int height)
{
    return width > 0 && height > 0 && width <= 4096 && height <= 4096 && width * height <= 8847360;
}
#ifdef __APPLE__
GtkMediaStream* mac_camera(GInputStream* input);
#endif

// All local views use the same reported values, independent of the open plate.
struct PrinterSummary
{
    explicit PrinterSummary(const App::Lan::Report& report);
    static bool reachable(const App::Lan::Report& report);
    static bool printing(const App::Lan::Report& report);
    std::string state, availability, value, percent, remaining, layer, nozzle, bed, details;
    double      fraction = 0;
};

// The selector, toolbar, controls and camera share one printer session.
// The window coordinator owns the monitor. Service and widget callbacks hold weak references.
class PrinterMonitor final : public std::enable_shared_from_this<PrinterMonitor>
{
public:
    using Clock = std::chrono::steady_clock;
    PrinterMonitor(App::Lan::PrinterService& service,
                   GtkWindow*                parent,
                   const App::Lan::Report&   initial,
                   Clock::time_point         sampled = Clock::now());
    ~PrinterMonitor();
    bool                    connected() const { return watching && !lost; }
    const App::Lan::Report& current() const { return report; }
    bool                    has_view() const;
    bool                    local() const { return bool(refresh); }
    bool                    connection_lost() const { return lost; }
    bool                    can_control(App::Lan::Action action) const;
    auto                    updated() const { return received; }
    size_t                  job_generation() const { return generation; }
    void                    watch();
    void                    hand_off();
    void                    bind_window(std::function<void()> changed);
    static bool             video_available();
    void                    open_camera();
    void                    sync_light(GtkToggleButton* button);
    void                    set_light(bool on, std::function<void(const char*)> failure = {});
    void                    attach(App::Lan::Update update, std::function<void()> disconnected);
    void                    detach();
    void                    receive(const App::Lan::Report& data);
    void                    controlling(bool active);

private:
    App::Lan::PrinterService& service;
    GtkWindow*                parent;
    App::Lan::Report          report;
    Clock::time_point         received;
    size_t                    generation = 0;
    unsigned                  serial     = 0;
    App::Lan::Update          update;
    std::function<void()>     disconnected, refresh;
    bool                      watching = false, lost = false, syncing = false, pending = false, control = false;
    const char*               light_error = nullptr;

    GtkWindow*       camera = nullptr;
    GtkWidget *      light = nullptr, *retry = nullptr;
    GtkPicture*      picture = nullptr;
    AdwStatusPage*   status  = nullptr;
    AdwToastOverlay* overlay = nullptr;
    GtkStack*        stack   = nullptr;
    GtkMediaStream*  media   = nullptr;
    GSource*         stall   = nullptr;
    GtkWidget *      strip = nullptr, *track = nullptr, *progress = nullptr, *remaining = nullptr, *layer = nullptr;
    void             sync();
    void             stream();
    void             display(App::Lan::Video video);
    void             stop_video();
    void             unavailable(App::Lan::CameraError error);
};
} // namespace SlicerKlein::Gnome
