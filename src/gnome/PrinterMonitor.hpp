#pragma once
#include "application/lan/PrinterService.hpp"
#include <adwaita.h>

namespace SlicerKlein::Gnome {
// The status dialog and camera are independent views of one printer session.
// Only Window owns the monitor. Service and widget callbacks hold weak references.
class PrinterMonitor final : public std::enable_shared_from_this<PrinterMonitor>
{
public:
    PrinterMonitor(App::Lan::PrinterService& service, GtkWindow* parent, const App::Lan::Report& initial);
    ~PrinterMonitor();
    bool                    connected() const { return watching && !lost; }
    const App::Lan::Report& current() const { return report; }
    void attach(GtkWidget* camera_row, GtkWidget* switch_row, App::Lan::Update update, std::function<void()> disconnected);
    void detach();
    void receive(const App::Lan::Report& data);
    void controlling(bool active);

private:
    App::Lan::PrinterService& service;
    GtkWindow*                parent;
    App::Lan::Report          report;
    App::Lan::Update          update;
    std::function<void()>     disconnected;
    GtkWidget *               camera_row = nullptr, *switch_row = nullptr;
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
    void             release_if_unused();
    void             sync();
    void             set_light(bool on);
    void             open_camera();
    void             stream();
    void             display(App::Lan::Video video);
    void             stop_video();
    void             unavailable(App::Lan::CameraError error);
};
} // namespace SlicerKlein::Gnome
