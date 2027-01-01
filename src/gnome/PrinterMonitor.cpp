// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "PrinterMonitor.hpp"
#include "Window.hpp"
#include <glib/gi18n.h>
#include <algorithm>

namespace SlicerKlein::Gnome {
using namespace App::Lan;

namespace {
std::string status_text(const Report& report)
{
    if (report.error)
        return _("Printer error ") + std::to_string(report.error);
    switch (report.status) {
    case Status::Cloud: return _("LAN Mode is off");
    case Status::Unavailable: return _("No response");
    case Status::Idle: return _("Idle");
    case Status::Printing: return _("Printing");
    case Status::Paused: return _("Paused");
    case Status::Busy: return _("Busy");
    default: return _("Unknown state");
    }
}

} // namespace

bool PrinterSummary::reachable(const Report& report)
{
    return report.status != Status::Unavailable && report.status != Status::Cloud && !report.device.fingerprint.empty();
}

bool PrinterSummary::printing(const Report& report) { return report.status == Status::Printing || report.status == Status::Paused; }

PrinterSummary::PrinterSummary(const Report& report) : state(status_text(report)), availability(state), value(state)
{
    auto temperature = [](const auto& value) { return value ? App::decimal(*value) + " °C" : std::string("—"); };
    nozzle           = temperature(report.nozzle);
    bed              = temperature(report.bed);
    if (!report.error && report.status == Status::Idle)
        availability = _("Free");
    if (!printing(report))
        return;
    // A paused job still occupies the printer.
    if (!report.error)
        availability = _("Busy");
    if (report.progress) {
        auto progress = std::clamp(*report.progress, 0., 100.);
        fraction      = progress / 100;
        percent       = App::decimal(progress) + "%";
        if (!report.error)
            value = report.status == Status::Paused ? state + "  " + percent : percent;
    }
    if (report.minutes)
        remaining = App::decimal(*report.minutes) + _(" min left");
    if (report.layer) {
        layer = std::string(_("Layer")) + " " + App::decimal(*report.layer);
        if (report.total)
            layer += " / " + App::decimal(*report.total);
    }
    for (auto& field : {percent, layer, remaining})
        if (!field.empty())
            details += (details.empty() ? "" : "  ·  ") + field;
}

PrinterMonitor::PrinterMonitor(PrinterService& service, GtkWindow* parent, const Report& initial, Clock::time_point sampled)
    : service(service), parent(parent), report(initial), received(sampled)
{
    // Memory is reused, so a pointer cannot tell two sessions apart in a log.
    static unsigned last = 0;
    serial               = ++last;
}

PrinterMonitor::~PrinterMonitor()
{
    g_debug("Printer watch %u ended", serial);
    stop_video();
    if (camera)
        gtk_window_destroy(camera);
    if (watching)
        service.release();
}

void PrinterMonitor::bind_window(std::function<void()> changed)
{
    refresh = std::move(changed);
    watch();
    sync();
}

void PrinterMonitor::attach(Update changed_report, std::function<void()> on_disconnect)
{
    update       = std::move(changed_report);
    disconnected = std::move(on_disconnect);
    watch();
    sync();
}

void PrinterMonitor::watch()
{
    auto weak = weak_from_this();
    if (!watching) {
        watching = true;
        g_debug("Printer watch %u started", serial);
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
                g_debug("Printer watch %u lost its connection", self->serial);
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
}

// Stop observation without tearing down the broker session used for the transfer.
void PrinterMonitor::hand_off()
{
    g_debug("Printer watch %u handed its session over", serial);
    watching = false;
    service.unwatch();
}

void PrinterMonitor::detach()
{
    update       = {};
    disconnected = {};
    sync();
}

bool PrinterMonitor::has_view() const
{
    return camera || update || pending || control || (local() && connected() && PrinterSummary::printing(report));
}

void PrinterMonitor::receive(const Report& data)
{
    if (lost)
        return;
    if (report.camera_light != data.camera_light)
        light_error = nullptr;
    // The file name and task ID can arrive separately during warm-up.
    const bool job_changed = (!report.task.empty() && report.task != data.task) || (!report.job.empty() && report.job != data.job);
    if (job_changed)
        ++generation;
    if (report.status != data.status || job_changed || report.error != data.error)
        g_debug("Printer watch %u: status %d, error %d, job generation %zu", serial, int(data.status), data.error, generation);
    received = Clock::now();
    report   = data;
    if (update)
        update(report);
    sync();
}

bool PrinterMonitor::can_control(App::Lan::Action action) const
{
    using App::Lan::Action;
    if (!connected() || control || !report.supported || report.task.empty())
        return false;
    return (report.status == Status::Printing && action != Action::Resume) || (report.status == Status::Paused && action != Action::Pause);
}

void PrinterMonitor::controlling(bool active)
{
    control = active;
    sync();
}

void PrinterMonitor::sync()
{
    // The local toolbar remains a live view even when the printer becomes idle.
    if (lost && watching && !has_view()) {
        watching = false;
        service.release();
    }
    if (refresh)
        refresh();
    if (camera) {
        const bool present = report.camera == CameraAvailability::Present;
        sync_light(GTK_TOGGLE_BUTTON(light));
        if (lost || !light_error)
            adw_toast_overlay_dismiss_all(overlay);
        gtk_widget_set_sensitive(retry, connected() && present);
        const PrinterSummary summary(report);
        gtk_widget_set_visible(strip, connected() && PrinterSummary::printing(report));
        gtk_widget_set_visible(track, !summary.percent.empty());
        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(track), summary.fraction);
        gtk_label_set_text(GTK_LABEL(progress), summary.value.c_str());
        gtk_label_set_text(GTK_LABEL(remaining), summary.remaining.c_str());
        gtk_label_set_text(GTK_LABEL(layer), summary.layer.c_str());
    }
}

// Both buttons display the confirmed reading, including during a pending write.
void PrinterMonitor::sync_light(GtkToggleButton* button)
{
    syncing = true;
    gtk_toggle_button_set_active(button, connected() && report.camera_light.value_or(false));
    syncing = false;
    gtk_widget_set_sensitive(GTK_WIDGET(button), connected() && !pending && !control && report.camera_light.has_value());
    const char* note = lost                 ? _("Connection Lost") :
                       pending              ? _("Waiting for printer…") :
                       !report.camera_light ? _("The printer hasn’t reported a camera light.") :
                       light_error          ? light_error :
                       *report.camera_light ? _("Turn Printer Light Off") :
                                              _("Turn Printer Light On");
    gtk_widget_set_tooltip_text(GTK_WIDGET(button), note);
}

void PrinterMonitor::set_light(bool on, std::function<void(const char*)> failure)
{
    if (syncing || !connected() || control || pending || !report.camera_light || *report.camera_light == on)
        return;
    pending     = true;
    light_error = nullptr;
    sync();
    service.set_light(report.device, on, [weak = weak_from_this(), failure = std::move(failure)](auto result) {
        auto self = weak.lock();
        if (!self || self->lost)
            return;
        self->pending = false;
        if (auto data = std::get_if<Report>(&result))
            return self->receive(*data);
        self->light_error = std::get<Problem>(result).reason == Error::Refused ? _("The printer refused the light change.") :
                                                                                 _("Light change unconfirmed. Check the printer.");
        self->sync();
        if (failure)
            failure(self->light_error);
        else if (self->camera)
            adw_toast_overlay_add_toast(self->overlay, adw_toast_new(self->light_error));
    });
}

namespace {
constexpr unsigned STALL_SECONDS = 15;

void toggle_fullscreen(GtkWindow* window)
{
    if (gtk_window_is_fullscreen(window))
        gtk_window_unfullscreen(window);
    else
        gtk_window_fullscreen(window);
}
} // namespace

bool PrinterMonitor::video_available()
{
#ifdef __APPLE__
    // The camera has its own player. Honor GTK's explicit playback opt-out.
    return g_strcmp0(g_getenv("GTK_MEDIA"), "none") != 0;
#else
    // GTK selects its media implementation once. Its "none" fallback can't
    // play any stream, so don't ask a printer to start one.
    static const bool available = [] {
        g_autoptr(GtkMediaStream) player = gtk_media_file_new();
        auto point                       = g_io_extension_point_lookup(GTK_MEDIA_FILE_EXTENSION_POINT_NAME);
        auto none                        = g_io_extension_point_get_extension_by_name(point, "none");
        return !none || G_OBJECT_TYPE(player) != g_io_extension_get_type(none);
    }();
    return available;
#endif
}

void PrinterMonitor::open_camera()
{
    if (!connected() || report.camera != CameraAvailability::Present || !video_available())
        return;
    if (camera)
        return gtk_window_present(camera);

    auto weak = weak_from_this();
    camera    = GTK_WINDOW(adw_window_new());
    gtk_window_set_application(camera, gtk_window_get_application(parent));
    gtk_window_set_title(camera, _("Printer Camera"));
    gtk_window_set_default_size(camera, 480, 370);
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
    strip = gtk_button_new();
    gtk_widget_add_css_class(strip, "flat");
    gtk_widget_set_tooltip_text(strip, _("Show Print in Workspace"));
    auto box = GTK_BOX(gtk_box_new(GTK_ORIENTATION_VERTICAL, 5));
    track    = gtk_progress_bar_new();
    gtk_box_append(box, track);
    auto labels = GTK_BOX(gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8));
    progress    = gtk_label_new(nullptr);
    remaining   = gtk_label_new(nullptr);
    layer       = gtk_label_new(nullptr);
    gtk_widget_add_css_class(progress, "heading");
    gtk_widget_add_css_class(layer, "dim-label");
    gtk_widget_set_hexpand(remaining, true);
    for (auto label : {progress, remaining, layer}) {
        gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
        gtk_widget_add_css_class(label, "numeric");
        gtk_box_append(labels, label);
    }
    gtk_box_append(box, GTK_WIDGET(labels));
    gtk_button_set_child(GTK_BUTTON(strip), GTK_WIDGET(box));
    clicked(strip, [weak] {
        if (auto self = weak.lock(); self && self->connected()) {
            gtk_window_present(self->parent);
            g_action_group_activate_action(G_ACTION_GROUP(self->parent), "printer-status", nullptr);
        }
    });
    adw_toolbar_view_add_bottom_bar(toolbar, strip);
    adw_window_set_content(ADW_WINDOW(camera), GTK_WIDGET(toolbar));
    fired(camera, "unrealize", [weak] {
        if (auto self = weak.lock()) {
            self->stop_video();
            self->camera = nullptr;
            self->service.camera({});
            self->sync();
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
    stop_video();
    auto input = std::get<CameraStream>(std::move(value));
#ifdef __APPLE__
    g_autoptr(GtkMediaStream) player = mac_camera(input.get());
#else
    g_autoptr(GtkMediaStream) player = gtk_media_file_new_for_input_stream(input.get());
#endif
    media = GTK_MEDIA_STREAM(g_object_ref(player));
    gtk_media_stream_set_muted(media, true);
    gtk_picture_set_paintable(picture, GDK_PAINTABLE(media));

    // GTK owns decoding and presentation. Only reveal the picture once video
    // arrives, and never leave a frozen image looking like a live feed.
    stall = g_timeout_source_new_seconds(STALL_SECONDS);
    g_source_set_callback(
        stall,
        [](gpointer data) -> gboolean {
            static_cast<PrinterMonitor*>(data)->unavailable(CameraError::Interrupted);
            return G_SOURCE_REMOVE;
        },
        this, nullptr);
    g_source_attach(stall, nullptr);
    auto weak = weak_from_this();
    fired(player, "invalidate-contents", [weak, player] {
        auto self = weak.lock();
        if (!self || self->media != player)
            return;
        auto paintable = GDK_PAINTABLE(player);
        auto width     = gdk_paintable_get_intrinsic_width(paintable);
        auto height    = gdk_paintable_get_intrinsic_height(paintable);
        if (width <= 0 || height <= 0)
            return;
        if (!camera_size_supported(width, height))
            return self->unavailable(CameraError::Decode);
        g_source_set_ready_time(self->stall, g_get_monotonic_time() + STALL_SECONDS * G_TIME_SPAN_SECOND);
        if (gtk_stack_get_visible_child(self->stack) != GTK_WIDGET(self->picture))
            gtk_stack_set_visible_child(self->stack, GTK_WIDGET(self->picture));
    });
    auto check = [weak, player] {
        auto self = weak.lock();
        if (!self || self->media != player)
            return;
        if (auto error = gtk_media_stream_get_error(player)) {
            if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED))
                return self->unavailable(CameraError::NoDecoder);
            bool live = gtk_stack_get_visible_child(self->stack) == GTK_WIDGET(self->picture);
            return self->unavailable(live ? CameraError::Interrupted : CameraError::Decode);
        }
        if (gtk_media_stream_get_ended(player))
            return self->unavailable(CameraError::Interrupted);
        if (gtk_media_stream_is_prepared(player) && !gtk_media_stream_has_video(player))
            self->unavailable(CameraError::Decode);
    };
    for (auto property : {"prepared", "error", "ended"})
        changed(player, property, check);
    check();
    if (media == player)
        gtk_media_stream_play(media);
}

void PrinterMonitor::stop_video()
{
    if (!media)
        return;
    // Invalidate callbacks before clearing the stream, which emits notifications.
    g_autoptr(GtkMediaStream) player = g_steal_pointer(&media);
    g_source_destroy(stall);
    g_clear_pointer(&stall, g_source_unref);
    gtk_picture_set_paintable(picture, nullptr);
    gtk_media_stream_pause(player);
    gtk_media_file_clear(GTK_MEDIA_FILE(player));
}

void PrinterMonitor::unavailable(CameraError error)
{
    stop_video();
    service.camera({});
    const char *title = nullptr, *description = nullptr;
    switch (error) {
    case CameraError::Missing:
        title       = _("Camera Not Detected");
        description = _("Check the camera cable, then reconnect to the printer.");
        break;
    case CameraError::Stream:
        title       = _("Video Unavailable");
        description = _("Close other camera viewers and try again.");
        break;
    case CameraError::Connection:
        title       = lost ? _("Connection Lost") : _("Cannot Reach Camera");
        description = lost ? _("Choose Reconnect in the bottom-right printer actions menu.") :
                             _("Check the printer’s network connection and try again.");
        break;
    case CameraError::NoDecoder:
        title       = _("Video Playback Unavailable");
#ifdef __APPLE__
        description = _("The printer camera needs H.264 video in an FLV stream.");
#else
        description = _("Install GStreamer support for GTK and try again.");
#endif
        break;
    case CameraError::Decode:
        title       = _("Cannot Play Video");
        description = _("Try again. If the problem continues, check that your system supports the camera’s video format.");
        break;
    case CameraError::Interrupted:
        title       = _("Video Interrupted");
        description = _("The camera stopped sending frames. Try again to resume.");
        break;
    }
    adw_status_page_set_icon_name(status, "camera-video-symbolic");
    adw_status_page_set_title(status, title);
    adw_status_page_set_description(status, description);
    gtk_widget_set_visible(retry, !lost);
    gtk_stack_set_visible_child(stack, GTK_WIDGET(status));
}
} // namespace SlicerKlein::Gnome
