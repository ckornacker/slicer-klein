#include "PrinterMonitor.hpp"
#include "Window.hpp"
#include <glib/gi18n.h>

namespace SlicerKlein::Gnome {
using namespace App::Lan;

PrinterMonitor::PrinterMonitor(PrinterService& service, GtkWindow* parent, const Report& initial)
    : service(service), parent(parent), report(initial)
{}

PrinterMonitor::~PrinterMonitor()
{
    if (camera)
        gtk_window_destroy(camera);
    if (watching)
        service.release();
}

void PrinterMonitor::attach(GtkWidget* open, GtkWidget* toggle, Update changed_report, std::function<void()> on_disconnect)
{
    camera_row   = open;
    switch_row   = toggle;
    update       = std::move(changed_report);
    disconnected = std::move(on_disconnect);
    auto weak    = weak_from_this();
    fired(open, "activated", [weak] {
        if (auto self = weak.lock())
            self->open_camera();
    });
    changed(toggle, "active", [weak, toggle] {
        if (auto self = weak.lock(); self && self->switch_row == toggle)
            self->set_light(adw_switch_row_get_active(ADW_SWITCH_ROW(toggle)));
    });
    if (!watching) {
        watching = true;
        service.watch(
            report.device,
            [weak](const Report& current) {
                if (auto self = weak.lock())
                    self->receive(current);
            },
            [weak] {
                auto self = weak.lock();
                if (!self)
                    return;
                self->lost    = true;
                self->pending = false;
                self->report.camera_light.reset();
                self->sync();
                if (self->camera)
                    self->unavailable(CameraError::Connection);
                if (self->disconnected)
                    self->disconnected();
            });
    }
    sync();
}

void PrinterMonitor::detach()
{
    camera_row = switch_row = nullptr;
    update                  = {};
    disconnected            = {};
    release_if_unused();
}

void PrinterMonitor::release_if_unused()
{
    if (!camera && !camera_row && watching) {
        watching = false;
        service.release();
    }
}

void PrinterMonitor::receive(const Report& data)
{
    if (lost)
        return;
    if (report.camera_light != data.camera_light)
        light_error = nullptr;
    report = data;
    if (update)
        update(report);
    sync();
}

void PrinterMonitor::controlling(bool active)
{
    control = active;
    sync();
}

void PrinterMonitor::sync()
{
    syncing             = true;
    const bool  present = report.camera == CameraAvailability::Present;
    const bool  enabled = connected() && !pending && !control && report.camera_light.has_value();
    const char* note    = lost                 ? _("Refresh to reconnect.") :
                          pending              ? _("Waiting for printer…") :
                          !report.camera_light ? _("The printer hasn’t reported a camera light.") :
                                                 light_error;
    if (camera_row) {
        gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(camera_row), connected() && present);
        adw_action_row_set_subtitle(ADW_ACTION_ROW(camera_row), lost ? _("Refresh to reconnect.") :
                                                                report.camera == CameraAvailability::Missing ?
                                                                       _("No camera detected. Check the camera cable.") :
                                                                !present ? _("The printer hasn’t reported a camera.") :
                                                                camera   ? _("Show the camera window") :
                                                                           _("Watch live video in a separate window"));
        gtk_widget_set_visible(switch_row, present);
        adw_switch_row_set_active(ADW_SWITCH_ROW(switch_row), report.camera_light.value_or(false));
        gtk_widget_set_sensitive(switch_row, enabled);
        adw_action_row_set_subtitle(ADW_ACTION_ROW(switch_row), note ? note : "");
    }
    if (camera) {
        if (lost || !light_error)
            adw_toast_overlay_dismiss_all(overlay);
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(light), report.camera_light.value_or(false));
        gtk_widget_set_sensitive(light, enabled);
        gtk_widget_set_tooltip_text(light, note ? note : _("Camera Light"));
        gtk_widget_set_sensitive(retry, connected() && present);
    }
    syncing = false;
}

void PrinterMonitor::set_light(bool on)
{
    if (syncing || !connected() || control || pending || !report.camera_light || *report.camera_light == on)
        return;
    pending     = true;
    light_error = nullptr;
    sync();
    service.set_light(report.device, on, [weak = weak_from_this()](auto result) {
        auto self = weak.lock();
        if (!self || self->lost)
            return;
        self->pending = false;
        if (auto data = std::get_if<Report>(&result))
            return self->receive(*data);
        self->light_error = std::get<Problem>(result).reason == Error::Refused ? _("The printer refused the light change.") :
                                                                                 _("Light change unconfirmed. Check the printer.");
        self->sync();
        if (self->camera)
            adw_toast_overlay_add_toast(self->overlay, adw_toast_new(self->light_error));
    });
}

namespace {
void toggle_fullscreen(GtkWindow* window)
{
    if (gtk_window_is_fullscreen(window))
        gtk_window_unfullscreen(window);
    else
        gtk_window_fullscreen(window);
}

constexpr FrameRate limits[] = {FrameRate::Low, FrameRate::Normal, FrameRate::High};
} // namespace

void PrinterMonitor::open_camera()
{
    if (!connected() || report.camera != CameraAvailability::Present)
        return;
    if (camera)
        return gtk_window_present(camera);

    auto weak = weak_from_this();
    camera    = GTK_WINDOW(adw_window_new());
    gtk_window_set_application(camera, gtk_window_get_application(parent));
    gtk_window_set_title(camera, _("Printer Camera"));
    gtk_window_set_default_size(camera, 960, 590);
    auto toolbar = ADW_TOOLBAR_VIEW(adw_toolbar_view_new());
    auto header  = ADW_HEADER_BAR(adw_header_bar_new());
    auto title   = adw_window_title_new(_("Printer Camera"), report.name.empty() ? report.model.c_str() : report.name.c_str());
    adw_header_bar_set_title_widget(header, title);
    adw_toolbar_view_add_top_bar(toolbar, GTK_WIDGET(header));
    light = gtk_toggle_button_new();
    gtk_button_set_icon_name(GTK_BUTTON(light), "display-brightness-symbolic");
    gtk_accessible_update_property(GTK_ACCESSIBLE(light), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Camera Light"), -1);
    adw_header_bar_pack_start(header, light);
    fired(light, "toggled", [weak, button = light] {
        if (auto self = weak.lock(); self && self->camera && self->light == button)
            self->set_light(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(button)));
    });
    const char* rates[] = {_("5 fps"), _("15 fps"), _("30 fps"), nullptr};
    auto        limit   = gtk_drop_down_new_from_strings(rates);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(limit), 1);
    service.frame_rate(FrameRate::Normal);
    gtk_widget_set_tooltip_text(limit, _("Maximum Frame Rate"));
    gtk_accessible_update_property(GTK_ACCESSIBLE(limit), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Maximum Frame Rate"), -1);
    adw_header_bar_pack_start(header, limit);
    changed(limit, "selected", [weak, limit] {
        auto index = gtk_drop_down_get_selected(GTK_DROP_DOWN(limit));
        if (auto self = weak.lock(); self && index < std::size(limits))
            self->service.frame_rate(limits[index]);
    });

    auto fullscreen = gtk_button_new();
    adw_header_bar_pack_end(header, fullscreen);
    auto sync_fullscreen = [win = camera, fullscreen] {
        bool full = gtk_window_is_fullscreen(win);
        gtk_button_set_icon_name(GTK_BUTTON(fullscreen), full ? "view-restore-symbolic" : "view-fullscreen-symbolic");
        gtk_widget_set_tooltip_text(fullscreen, full ? _("Leave Fullscreen (Esc)") : _("Fullscreen (F11)"));
    };
    sync_fullscreen();
    changed(camera, "fullscreened", sync_fullscreen);
    clicked(fullscreen, [win = camera] { toggle_fullscreen(win); });
    auto keys = gtk_event_controller_key_new();
    g_signal_connect(keys, "key-pressed",
                     G_CALLBACK(+[](GtkEventControllerKey*, guint key, guint, GdkModifierType, GtkWindow* win) -> gboolean {
                         if (key == GDK_KEY_F11 || (key == GDK_KEY_Escape && gtk_window_is_fullscreen(win))) {
                             toggle_fullscreen(win);
                             return true;
                         }
                         return false;
                     }),
                     camera);
    gtk_widget_add_controller(GTK_WIDGET(camera), keys);

    overlay = ADW_TOAST_OVERLAY(adw_toast_overlay_new());
    stack   = GTK_STACK(gtk_stack_new());
    picture = GTK_PICTURE(gtk_picture_new());
    gtk_picture_set_content_fit(picture, GTK_CONTENT_FIT_CONTAIN);
    gtk_picture_set_alternative_text(picture, _("Live printer video"));
    gtk_widget_add_css_class(GTK_WIDGET(picture), "osd");
    status = ADW_STATUS_PAGE(adw_status_page_new());
    retry  = gtk_button_new_with_label(_("Try Again"));
    gtk_widget_set_halign(retry, GTK_ALIGN_CENTER);
    gtk_widget_add_css_class(retry, "pill");
    gtk_widget_add_css_class(retry, "suggested-action");
    clicked(retry, [weak] {
        if (auto self = weak.lock())
            self->stream();
    });
    adw_status_page_set_child(status, retry);
    gtk_stack_add_child(stack, GTK_WIDGET(status));
    gtk_stack_add_child(stack, GTK_WIDGET(picture));
    adw_toast_overlay_set_child(overlay, GTK_WIDGET(stack));
    adw_toolbar_view_set_content(toolbar, GTK_WIDGET(overlay));
    adw_window_set_content(ADW_WINDOW(camera), GTK_WIDGET(toolbar));
    fired(camera, "unrealize", [weak] {
        if (auto self = weak.lock()) {
            self->camera = nullptr;
            self->service.camera({});
            self->sync();
            self->release_if_unused();
        }
    });
    sync();
    gtk_window_present(camera);
    stream();
}

void PrinterMonitor::stream()
{
    if (!camera || !connected() || report.camera != CameraAvailability::Present)
        return;
    gtk_widget_set_visible(retry, false);
    g_autoptr(AdwSpinnerPaintable) spinner = adw_spinner_paintable_new(GTK_WIDGET(status));
    adw_status_page_set_paintable(status, GDK_PAINTABLE(spinner));
    adw_status_page_set_title(status, _("Connecting to camera…"));
    adw_status_page_set_description(status, nullptr);
    gtk_stack_set_visible_child(stack, GTK_WIDGET(status));
    service.camera([weak = weak_from_this()](Video value) {
        if (auto self = weak.lock(); self && self->camera && self->connected())
            self->display(std::move(value));
    });
}

void PrinterMonitor::display(Video value)
{
    if (auto error = std::get_if<CameraError>(&value))
        return unavailable(*error);
    const auto& frame = std::get<VideoFrame>(value);
    if (!frame.pixels || frame.width <= 0 || frame.height <= 0 || frame.width > 4096 || frame.height > 4096 ||
        g_bytes_get_size(frame.pixels.get()) != gsize(frame.width * frame.height * 3))
        return unavailable(CameraError::Decode);
    g_autoptr(GdkTexture) image = gdk_memory_texture_new(frame.width, frame.height, GDK_MEMORY_R8G8B8, frame.pixels.get(), frame.width * 3);
    gtk_picture_set_paintable(picture, GDK_PAINTABLE(image));
    gtk_stack_set_visible_child(stack, GTK_WIDGET(picture));
}

void PrinterMonitor::unavailable(CameraError error)
{
    const char *title = nullptr, *description = nullptr;
    switch (error) {
    case CameraError::Missing:
        title       = _("Camera Not Detected");
        description = _("Check the camera cable, then refresh Printer Status.");
        break;
    case CameraError::Stream:
        title       = _("Video Unavailable");
        description = _("Close other camera viewers and try again.");
        break;
    case CameraError::Connection:
        title       = lost ? _("Connection Lost") : _("Cannot Reach Camera");
        description = lost ? _("Refresh or reopen Printer Status to reconnect.") :
                             _("Check the printer’s network connection and try again.");
        break;
    case CameraError::NoDecoder:
        title       = _("FFmpeg Required");
        description = _("Install FFmpeg to play live video, then try again.");
        break;
    case CameraError::Decode:
        title       = _("Cannot Decode Video");
        description = _("Check that FFmpeg supports the printer’s video format.");
        break;
    case CameraError::Interrupted:
        title       = _("Video Interrupted");
        description = _("The camera stopped sending frames. Try again to resume.");
        break;
    }
    gtk_picture_set_paintable(picture, nullptr);
    adw_status_page_set_icon_name(status, "camera-video-symbolic");
    adw_status_page_set_title(status, title);
    adw_status_page_set_description(status, description);
    gtk_widget_set_visible(retry, !lost);
    gtk_stack_set_visible_child(stack, GTK_WIDGET(status));
}
} // namespace SlicerKlein::Gnome
