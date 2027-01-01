// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "Forms.hpp"
#include "PrinterTools.hpp"
#include "mcp/Automation.hpp"
#include "mcp/Connection.hpp"
#include <gio/gunixsocketaddress.h>
#include <sys/stat.h>
#include <sys/un.h>
#ifdef __APPLE__
#include <cerrno>
#include <fcntl.h>
#include <glib-unix.h>
#include <sys/event.h>
#include <unistd.h>
#endif

namespace SlicerKlein::Gnome {
using namespace App;
using namespace App::Automation;

// A listener belongs to one window. Each connection gets independent grants,
// ephemeral handles and a single serialized request stream. Async callbacks
// retain the connection but only a weak reference to the window owner.
struct Window::Sharing : std::enable_shared_from_this<Sharing>
{
    Window&         window;
    std::string     id = session_id();
    fs::path        path;
    GSocketService* service = g_socket_service_new();
    struct Client : std::enable_shared_from_this<Client>
    {
        std::weak_ptr<Sharing>                              owner;
        GSocketConnection*                                  socket;
        Session                                             session;
        std::atomic_bool                                    stop{false};
        std::string                                         workspace;
        AdwDialog*                                          authorization = nullptr; // Owned by the window until closed.
        std::shared_ptr<PrinterTools>                       printers;
        std::unique_ptr<GSource, decltype(&g_source_unref)> disconnect{nullptr, g_source_unref};
#ifdef __APPLE__
        int hangups = -1;
#endif
        std::string                                         buffer;
        guint32                                             length  = 0;
        bool                                                granted = false;
        Client(std::shared_ptr<Sharing> share, GSocketConnection* peer) : owner(share), socket(G_SOCKET_CONNECTION(g_object_ref(peer)))
        {
            session.profiles = share->window.profiles;
            session.live     = true;
            session.writable = false;
            session.desktop  = [this](auto& name, auto& a) { return desktop(name, a); };
        }
        ~Client()
        {
#ifdef __APPLE__
            if (hangups >= 0)
                ::close(hangups);
#endif
            g_object_unref(socket);
        }
        void close()
        {
            if (stop.exchange(true))
                return;
            if (authorization)
                adw_dialog_force_close(authorization);
            if (disconnect)
                g_source_destroy(disconnect.get());
            if (printers) {
                printers->revoke();
                printers.reset();
            }
            g_io_stream_close(G_IO_STREAM(socket), nullptr, nullptr);
            if (auto share = owner.lock(); share && share->client.get() == this)
                share->client.reset();
            owner.reset();
        }
        bool unavailable(Window& w) const
        {
            return w.busy || w.closing || adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(w.window()));
        }
        Json set_view(Window& w, const Json& a)
        {
            auto&  doc     = w.history.project;
            size_t index   = a.contains("plate_id") ? find_plate(doc, a.at("plate_id")) : doc.active;
            auto&  pl      = doc.plates.at(index);
            auto   mode    = a.value("mode", "prepare");
            bool   preview = mode == "preview";
            size_t low = a.value("layer", 1u), high = a.value("end_layer", low);
            if (preview)
                require(w.results.count(index) && low <= high && high <= w.results.at(index)->layers.size(),
                        "Choose an existing preview layer interval.");
            else
                require(!a.contains("layer") && !a.contains("end_layer"), "Set mode to preview before choosing layers.");
            std::set<int> selected;
            if (a.contains("selection"))
                for (auto& id : a.at("selection"))
                    selected.insert(find_part(pl, id));
            if (a.contains("selection")) {
                pl.choose(-1);
                for (auto i : selected)
                    pl.choose(i, true);
            }
            w.switch_plate(index);
            auto& view = w.view;
            adw_toggle_group_set_active(ADW_TOGGLE_GROUP(w.get("mode")), preview ? 1 : 0);
            if (preview) {
                view.scheme = Automation::index_of(schemes, a.value("color_by", "feature"));
                view.tool   = a.value("slot", 0u);
                auto mask   = [&](const char* key, const auto& choices, unsigned fallback) {
                    if (!a.contains(key))
                        return fallback;
                    unsigned bits = 0;
                    for (auto& value : a.at(key))
                        bits |= 1u << Automation::index_of(choices, value);
                    return bits;
                };
                view.features = mask("features", features, 31);
                view.markers  = mask("events", markers, 0);
                if (!a.contains("layer") && !a.contains("end_layer"))
                    high = w.result->layers.size();
                view.start_layer = low;
                gtk_check_button_set_active(GTK_CHECK_BUTTON(w.get("isolate")), low == high);
                gtk_range_set_value(GTK_RANGE(w.get("layers")), high);
            }
            for (auto key : {"labels", "handles"})
                if (a.contains(key))
                    g_action_group_change_action_state(G_ACTION_GROUP(w.window()), key, g_variant_new_boolean(a.at(key).get<bool>()));
            w.refresh();
            view.fit(true);
            if (a.contains("yaw_deg") || a.contains("pitch_deg"))
                view.direction(-a.value("yaw_deg", 0.) * M_PI / 180, (90. - a.value("pitch_deg", 35.)) * M_PI / 180);
            view.perspective = a.value("perspective", view.perspective);
            view.zoom(a.value("zoom", 1.f));
            view.redraw();
            return {{"plate_id", pl.id}, {"mode", mode}};
        }
        Json desktop(const std::string& name, const Json& a)
        {
            auto share = owner.lock();
            require(bool(share), "Sharing stopped.");
            auto& w = share->window;
            if (name == "desktop_view")
                return set_view(w, a);
            if (name == "review_status" || name == "print_request_review" || name == "print_start_unattended") {
                require(bool(printers), "Printer requests have not been granted.");
                return printers->print(name, a);
            }
            require(name == "desktop_request", "Unknown desktop workflow.");
            auto action = a.at("action").get<std::string>();
            auto group  = G_ACTION_GROUP(w.window());
            require(g_action_group_has_action(group, action.c_str()) && g_action_group_get_action_enabled(group, action.c_str()),
                    "Workflow unavailable in current mode.");
            g_action_group_activate_action(group, action.c_str(), nullptr);
            return {{"state", "requested"}, {"action", action}};
        }

        static gboolean disconnected(gpointer ptr)
        {
            if (auto client = static_cast<std::weak_ptr<Client>*>(ptr)->lock())
                client->close();
            return G_SOURCE_REMOVE;
        }

        // Authorization, worker tasks and printer checks can all wait without
        // an outstanding socket read. Revoke them as soon as the peer leaves.
        bool watch_disconnect()
        {
            auto peer = g_socket_connection_get_socket(socket);
#ifdef __APPLE__
            // GLib's macOS poller reports readability but not G_IO_HUP. Watch
            // EOF via kqueue even while the handshake is waiting for approval.
            hangups = kqueue();
            if (hangups < 0 || fcntl(hangups, F_SETFD, FD_CLOEXEC) < 0)
                return false;
            struct kevent change;
            EV_SET(&change, g_socket_get_fd(peer), EVFILT_READ, EV_ADD | EV_CLEAR, NOTE_LOWAT, G_MAXINT, nullptr);
            if (kevent(hangups, &change, 1, nullptr, 0, nullptr) < 0)
                return false;
            disconnect.reset(g_unix_fd_source_new(hangups, G_IO_IN));
            auto notify = +[](int fd, GIOCondition, gpointer ptr) -> gboolean {
                struct kevent event;
                timespec      now{};
                int           count = kevent(fd, nullptr, 0, &event, 1, &now);
                if (count == 0 || (count < 0 && errno == EINTR) || (count > 0 && !(event.flags & (EV_EOF | EV_ERROR))))
                    return G_SOURCE_CONTINUE;
                return disconnected(ptr);
            };
#else
            disconnect.reset(g_socket_create_source(peer, GIOCondition(G_IO_HUP | G_IO_ERR), nullptr));
            auto notify = +[](GSocket*, GIOCondition, gpointer ptr) { return disconnected(ptr); };
#endif
            g_source_set_callback(disconnect.get(), G_SOURCE_FUNC(notify), new std::weak_ptr<Client>(weak_from_this()),
                                  [](gpointer ptr) { delete static_cast<std::weak_ptr<Client>*>(ptr); });
            return g_source_attach(disconnect.get(), g_main_context_get_thread_default()) != 0;
        }
        void authorize(int pid)
        {
            auto  share = owner.lock();
            auto& w     = share->window;
            Form  f(_("Allow Local Agent?"), 620);
            f.group(_("Share this window"), _("A local process wants to read this window, including future projects. Allow only an agent "
                                              "you just started. Turn off Agent Sharing to disconnect."));
            f.detail(_("Process ID"), std::to_string(pid));
            auto edits   = f.toggle(_("Edit and slice projects"), false);
            auto printer = f.toggle(_("Request LAN checks and printer dialogs"), false);
            adw_action_row_set_subtitle(ADW_ACTION_ROW(printer), _("Review prints and confirm printer controls here."));
            auto        unattended = f.toggle(_("Allow unattended printing"), false);
            auto        source     = f.choice(_("Filament source"), {_("Match ACE colors"), _("External spool")}, 0);
            const auto& project    = w.project();
            bool        supported  = w.profiles->machine(project).supports_lan_printing();
            bool selected = supported && !w.last_printer.fingerprint.empty() && w.last_printer_model == w.profiles->machine(project).model;
            std::string note;
            if (!supported)
                note = _("This printer profile does not support LAN printing.");
            else if (!selected)
                note = _("Connect to the printer through LAN Printers in this window first.");
            else {
                note = w.last_printer.address + "  ·  " + project.machine + "\n" + project.filament.substr(0, project.filament.find(" @")) +
                       "\n";
                for (const auto& [slot, profile] : project.materials)
                    note += _("Slot ") + std::to_string(slot) + "  ·  " + profile.substr(0, profile.find(" @")) + "\n";
                note += _("Allow one start without another prompt. Check the bed, nozzle and spools first. Heating can start immediately.");
            }
            adw_action_row_set_subtitle(ADW_ACTION_ROW(unattended), note.c_str());
            gtk_widget_set_sensitive(unattended, selected);
            g_object_bind_property(printer, "active", unattended, "visible", G_BINDING_SYNC_CREATE);
            g_object_bind_property(unattended, "active", source, "visible", G_BINDING_SYNC_CREATE);
            changed(printer, "active", [printer, unattended] {
                if (!active(printer))
                    adw_switch_row_set_active(ADW_SWITCH_ROW(unattended), false);
            });
            auto files = f.detail(_("Exchange directory (optional)"), _("Choose a folder…"));
            gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(files), true);
            adw_action_row_add_suffix(ADW_ACTION_ROW(files), gtk_image_new_from_icon_name("folder-open-symbolic"));
            auto directory = std::make_shared<fs::path>();
            auto chooser   = std::shared_ptr<GCancellable>(g_cancellable_new(), g_object_unref);
            fired(files, "activated", [&w, files, directory, chooser, weak = weak_from_this()] {
                w.path_dialog(
                    _("Choose Exchange Folder"), directory->string(),
                    [weak, files, directory](const fs::path& path) {
                        auto client = weak.lock();
                        if (!client || !client->authorization || client->stop)
                            return;
                        *directory = path;
                        adw_action_row_set_subtitle(ADW_ACTION_ROW(files), display_name(path).c_str());
                    },
                    true, chooser.get());
            });
            f.group("", _("Use a dedicated folder. The agent can import files and save copies there."));
            auto self = shared_from_this();
            authorization = f.dialog;
            fired(f.dialog, "closed", [self, chooser] {
                self->authorization = nullptr;
                g_cancellable_cancel(chooser.get());
                if (!self->granted)
                    self->close();
            });
            f.show(w.window(), _("Allow Access"), [self, directory, edits, printer, unattended, source, selected] {
                auto share = self->owner.lock();
                if (!share || self->stop)
                    return;
                if (!directory->empty()) {
                    if (!directory->is_absolute() || !fs::is_directory(*directory))
                        throw Error(_("Choose an existing folder."));
                    self->session.files = std::make_shared<Exchange>(*directory);
                }
                self->session.writable = active(edits);
                if (active(printer)) {
                    self->session.printers = true;
                    self->printers         = std::make_shared<PrinterTools>(share->window);
                    if (selected && active(unattended))
                        self->printers->allow_start(index_of(source) == 1);
                }
                self->granted = true;
                self->read();
            });
        }
        using Ref = std::shared_ptr<Client>;
        static Ref take(gpointer data)
        {
            std::unique_ptr<Ref> ref(static_cast<Ref*>(data));
            return *ref;
        }
        void read(bool body = false)
        {
            auto in = g_io_stream_get_input_stream(G_IO_STREAM(socket));
            if (!body)
                buffer.clear();
            g_input_stream_read_all_async(
                in, body ? static_cast<void*>(buffer.data()) : &length, body ? buffer.size() : 4, G_PRIORITY_DEFAULT, nullptr,
                [](GObject* stream, GAsyncResult* result, gpointer ptr) {
                    auto  self  = take(ptr);
                    gsize count = 0;
                    bool  body  = !self->buffer.empty();
                    if (self->owner.expired() || !g_input_stream_read_all_finish(G_INPUT_STREAM(stream), result, &count, nullptr) ||
                        count != (body ? self->buffer.size() : 4))
                        return self->close();
                    if (body)
                        return self->dispatch();
                    auto size = GUINT32_FROM_BE(self->length);
                    if (!size || size > request_limit)
                        return self->close();
                    self->buffer.resize(size);
                    self->read(true);
                },
                new Ref(shared_from_this()));
        }
        void reply(const Json& data)
        {
            if (owner.expired())
                return;
            auto bytes = data.dump(-1, ' ', false, Json::error_handler_t::replace);
            if (bytes.size() > response_limit)
                bytes = R"({"error":"Result too large. Request fewer items."})";
            length = GUINT32_TO_BE(guint32(bytes.size()));
            buffer.assign(reinterpret_cast<char*>(&length), 4);
            buffer += bytes;
            auto out = g_io_stream_get_output_stream(G_IO_STREAM(socket));
            g_output_stream_write_all_async(
                out, buffer.data(), buffer.size(), G_PRIORITY_DEFAULT, nullptr,
                [](GObject* stream, GAsyncResult* result, gpointer ptr) {
                    auto  self  = take(ptr);
                    gsize count = 0;
                    if (self->owner.expired() || !g_output_stream_write_all_finish(G_OUTPUT_STREAM(stream), result, &count, nullptr) ||
                        count != self->buffer.size())
                        return self->close();
                    self->read();
                },
                new Ref(shared_from_this()));
        }
        void dispatch()
        {
            try {
                auto share = owner.lock();
                if (!share)
                    return;
                auto& w    = share->window;
                auto  call = request(buffer);
                auto  name = call.at("name").get<std::string>();
                auto& a    = call.at("arguments");
                require(name != "workspace_close" && a.contains("workspace_id"), "Expected a workspace request.");
                if (workspace.empty()) {
                    require(name == "capabilities", "Expected a workspace handshake.");
                    workspace = a.at("workspace_id").get<std::string>();
                }
                require(a.at("workspace_id") == workspace, "Wrong workspace for this window.");
                if (name == "printer_request") {
                    require(printers && !w.closing, "Printer requests have not been granted in this window.");
                    printers->request(a, [weak = weak_from_this()](const Json& response) {
                        if (auto self = weak.lock())
                            self->reply(response);
                    });
                    return;
                }
                bool mutating = !catalog().at(name).at("annotations").at("readOnlyHint").get<bool>();
                if ((mutating || name == "job_status") && unavailable(w))
                    throw Error("Window busy or a dialog is open. Finish the current action first.");
                if (name == "edit_preview" || name == "render_view" || name == "model_inspect" || name == "pick_surface" ||
                    name == "project_open" || name == "viewer_open" || name == "project_save" || name == "export_file" ||
                    name == "slice_inspect") {
                    struct Work
                    {
                        Ref     client;
                        Json    call;
                        History snapshot;
                        Results results;
                        Json    response;
                    };
                    auto work             = new Work{shared_from_this(), std::move(call), w.history.snapshot(), w.results, {}};
                    g_autoptr(GTask) task = g_task_new(
                        nullptr, nullptr,
                        [](GObject*, GAsyncResult*, gpointer data) {
                            std::unique_ptr<Work> work(static_cast<Work*>(data));
                            auto                  self  = work->client;
                            auto                  share = self->owner.lock();
                            if (!share)
                                return;
                            auto& w      = share->window;
                            auto& result = work->response;
                            if (work->call.at("name") == "project_open" && !result.contains("error")) {
                                if (self->unavailable(w) || w.history.dirty() ||
                                    w.history.generation() != work->call.at("arguments").at("expected_generation"))
                                    return self->reply({{"error", "Window changed during open. Inspect again."}});
                                // The exchange file is a source, never the desktop save destination.
                                w.history.open(std::move(work->snapshot.project), false);
                                w.file.clear();
                                w.invalidate();
                                w.view.fit();
                                result["document_id"] = w.history.document_id();
                                result["generation"]  = w.history.generation();
                                result["copy"]        = true;
                            }
                            self->reply(result);
                        },
                        work);
                    g_task_set_task_data(task, work, nullptr);
                    g_task_run_in_thread(task, [](GTask* task, gpointer, gpointer data, GCancellable*) {
                        auto& work = *static_cast<Work*>(data);
                        try {
                            work.response = work.client->session.execute(work.call, work.snapshot, work.results, work.client->stop);
                        } catch (const std::exception& e) {
                            work.response = {{"error", e.what()}};
                        }
                        g_task_return_boolean(task, true);
                    });
                    return;
                }
                auto generation = w.history.generation();
                auto result     = session.execute(call, w.history, w.results, stop);
                if (printers && name == "capabilities") {
                    result["unattended_print"] = printers->may_start();
                    if (!a.contains("op"))
                        result["printing"] = printers->capabilities();
                }
                if (w.history.generation() != generation) {
                    if (name == "project_new")
                        w.file.clear();
                    if (name == "history_move" || name == "project_new")
                        w.invalidate();
                    else
                        w.switch_plate(w.project().active);
                    w.view.fit();
                } else if (name == "job_status" && result.value("state", "") == "complete" && w.results.count(w.project().active) &&
                           w.result != w.results.at(w.project().active)) {
                    w.switch_plate(w.project().active);
                    w.view.fit(true);
                }
                reply(result);
            } catch (const std::exception& e) {
                reply({{"error", e.what()}});
            }
        }
    };
    std::shared_ptr<Client> client;
    explicit Sharing(Window& w) : window(w) {}
    void start()
    {
        path = fs::path(runtime()) / id;
        require(path.native().size() < sizeof(sockaddr_un::sun_path), "Runtime path too long.");
        g_autoptr(GSocketAddress) address = g_unix_socket_address_new(path.c_str());
        if (!g_socket_listener_add_address(G_SOCKET_LISTENER(service), address, G_SOCKET_TYPE_STREAM, G_SOCKET_PROTOCOL_DEFAULT, nullptr,
                                           nullptr, nullptr))
            throw Error(_("Could not share this window."));
        chmod(path.c_str(), 0600);
        g_signal_connect(service, "incoming",
                         G_CALLBACK(+[](GSocketService*, GSocketConnection* socket, GObject*, Sharing* self) -> gboolean {
                             int pid = peer_pid(g_socket_get_fd(g_socket_connection_get_socket(socket)));
                             if (pid <= 0 || self->client || self->window.busy ||
                                 adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(self->window.window())))
                                 return TRUE;
                             auto client = std::make_shared<Client>(self->shared_from_this(), socket);
                             if (!client->watch_disconnect())
                                 return TRUE;
                             self->client = std::move(client);
                             self->client->authorize(pid);
                             return TRUE;
                         }),
                         this);
        g_socket_service_start(service);
    }
    ~Sharing()
    {
        g_signal_handlers_disconnect_by_data(service, this);
        g_socket_service_stop(service);
        g_socket_listener_close(G_SOCKET_LISTENER(service));
        g_object_unref(service);
        if (client)
            client->close();
        if (!path.empty()) {
            std::error_code ec;
            fs::remove(path, ec);
        }
    }
};

void Window::bind_sharing(AdwBreakpoint* small)
{
    g_autoptr(GSimpleAction) toggle = g_simple_action_new_stateful("share-agent", nullptr, g_variant_new_boolean(false));
    g_signal_connect(toggle, "change-state", G_CALLBACK(+[](GSimpleAction* action, GVariant* state, Window* self) {
                         bool start = g_variant_get_boolean(state);
                         if (start == bool(self->sharing))
                             return;
                         if (start) {
                             if (self->busy || self->closing ||
                                 adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(self->window())))
                                 return;
                             try {
                                 auto next = std::make_shared<Sharing>(*self);
                                 next->start();
                                 self->sharing = std::move(next);
                             } catch (const std::exception& e) {
                                 self->info(_("Action Failed"), e.what());
                                 return;
                             }
                         } else
                             self->sharing.reset();
                         g_simple_action_set_state(action, state);
                         if (start)
                             self->info(_("Share with an Agent"),
                                        std::string(_("Close this dialog, then ask your agent to connect to this window ID.")) + "\n\n" +
                                            self->sharing->id);
                         else
                             self->toast(_("Sharing stopped"));
                     }),
                     this);
    g_action_map_add_action(G_ACTION_MAP(window()), G_ACTION(toggle));
    fired(window(), "unrealize", [this, action = toggle] {
        sharing.reset();
        g_simple_action_set_state(action, g_variant_new_boolean(false));
    });
    auto make_button = [] {
        auto button = gtk_toggle_button_new();
        gtk_button_set_icon_name(GTK_BUTTON(button), "insert-link-symbolic");
        gtk_accessible_update_property(GTK_ACCESSIBLE(button), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Agent Sharing"), -1);
        gtk_widget_set_tooltip_text(button, _("Share with an Agent"));
        changed(button, "active", [button] {
            bool on = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(button));
            gtk_widget_set_tooltip_text(button, on ? _("Stop Sharing with Agents") : _("Share with an Agent"));
            if (on)
                gtk_widget_add_css_class(button, "accent");
            else
                gtk_widget_remove_css_class(button, "accent");
        });
        gtk_actionable_set_action_name(GTK_ACTIONABLE(button), "win.share-agent");
        return button;
    };
    auto header = make_button();
    auto bottom = make_button();
    adw_header_bar_pack_start(ADW_HEADER_BAR(get("header")), header);
    gtk_widget_set_visible(bottom, false);
    gtk_box_append(GTK_BOX(get("bottom")), bottom);
    adw_breakpoint_add_setters(small, G_OBJECT(header), "visible", false, bottom, "visible", true, nullptr);
    g_menu_append(G_MENU(get("menu")), _("Agent Sharing"), "win.share-agent");
}
} // namespace SlicerKlein::Gnome
