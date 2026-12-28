#include "Forms.hpp"
#include "LanClient.hpp"
#include "mcp/Automation.hpp"
#include "mcp/Connection.hpp"
#include <gio/gunixsocketaddress.h>
#include <sys/stat.h>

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
        std::weak_ptr<Sharing>      owner;
        GSocketConnection*          socket;
        Session                     session;
        std::shared_ptr<Review>     review;
        std::map<std::string, Json> printers;
        Clock::time_point           last_query{};
        std::string                 buffer;
        guint32                     length  = 0;
        bool                        granted = false;
        Client(std::shared_ptr<Sharing> share, GSocketConnection* peer) : owner(share), socket(G_SOCKET_CONNECTION(g_object_ref(peer)))
        {
            session.profiles = share->window.profiles;
            session.live     = true;
            session.writable = false;
            session.desktop  = [this](auto& name, auto& a) { return desktop(name, a); };
        }
        ~Client() { g_object_unref(socket); }
        void close()
        {
            session.stop = true;
            if (review)
                review->active = false;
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
            if (name == "review_status") {
                require(review && review->id == a.at("review_id"), "Unknown review.");
                return {{"review_id", review->id}, {"state", review->state.load()}};
            }
            if (name == "print_request_review") {
                auto id = a.at("printer_id").get<std::string>();
                require(printers.count(id), "Discover or check printers first.");
                require(w.result && w.results.at(w.project().active) == w.result &&
                            adw_toggle_group_get_active(ADW_TOGGLE_GROUP(w.get("mode"))) == 1,
                        "Open the current slice in Preview first.");
                review = std::make_shared<Review>();
                w.review_print(printers.at(id).dump(), review);
                return {{"review_id", review->id}, {"state", review->state.load()}};
            }
            auto action = a.at("action").get<std::string>();
            if (name == "desktop_request") {
                auto group = G_ACTION_GROUP(w.window());
                require(g_action_group_has_action(group, action.c_str()) && g_action_group_get_action_enabled(group, action.c_str()),
                        "Workflow unavailable in current mode.");
                g_action_group_activate_action(group, action.c_str(), nullptr);
            } else if (action == "history")
                w.print_history();
            else {
                auto id = a.value("printer_id", "");
                require(printers.count(id), "Discover or check printers first.");
                auto& r = printers.at(id);
                require(r.value("kobra", false), "Select an available Kobra 4.");
                if (action == "pause" || action == "resume" || action == "stop") {
                    auto state = r.value("status", "");
                    require(!r.value("task", "").empty() &&
                                ((state == "printing" && action != "resume") || (state == "paused" && action != "pause")),
                            "Check the active job before requesting this control.");
                }
                if (action == "camera")
                    require(r.value("camera", false), "Camera unavailable.");
                w.show_printer(r.dump(), action);
            }
            return {{"state", "requested"}, {"action", action}};
        }
        Json reports(std::string hosts, const Json& a)
        {
            require(session.printers, "Printer requests have not been granted.");
            bool discover = a.at("action") == "discover";
            auto id       = a.value("printer_id", "");
            if (a.at("action") == "status") {
                require(printers.count(id), "Discover or check printers first.");
                hosts = printers.at(id).at("address").get<std::string>();
            }
            require(discover || !hosts.empty(), "Configure printer addresses in LAN Printers or use discovery.");
            require(Clock::now() - last_query >= std::chrono::seconds(1), "Wait a second before querying the printer again.");
            last_query   = Clock::now();
            auto reports = Lan::request({{"op", discover ? "find" : "check"}, {"addresses", hosts}}).at("reports");
            require(reports.is_array() && reports.size() <= 16, "Invalid printer reports.");
            Json rows = Json::array();
            if (a.at("action") == "status") {
                auto previous = printers.at(id);
                printers.erase(id);
                require(reports.size() == 1 && reports.front().value("device", "") != "" &&
                            reports.front().value("device", "") == previous.value("device", ""),
                        "Printer changed or unavailable. Check printers again.");
            } else {
                printers.clear();
                id.clear();
            }
            for (auto& report : reports) {
                auto handle      = id.empty() ? session_id() : id;
                printers[handle] = report;
                Json item        = {{"printer_id", handle}};
                for (auto key : {"status", "kobra", "camera", "model", "metrics", "slots"})
                    if (report.contains(key))
                        item[key] = report.at(key);
                rows.push_back(item);
            }
            return {{"printers", rows}};
        }
        void authorize(int pid)
        {
            auto  share = owner.lock();
            auto& w     = share->window;
            Form  f(_("Allow Local Agent?"), 550);
            f.group(_("Share this window"), _("A local process wants to read this window, including future projects. Allow only an agent "
                                              "you just started. Stop sharing from the window header."));
            f.detail(_("Process ID"), std::to_string(pid));
            auto edits   = f.toggle(_("Edit and slice projects"), false);
            auto printer = f.toggle(_("Request LAN checks and printer dialogs"), false);
            auto files   = f.text(_("Exchange directory (optional)"), "");
            f.group("",
                    _("Use a dedicated folder. The agent can import files and save copies there. Printing still requires your approval."));
            auto self = shared_from_this();
            fired(f.dialog, "closed", [self] {
                if (!self->granted)
                    self->close();
            });
            f.show(w.window(), _("Allow Access"), [self, files, edits, printer] {
                auto root = content(files);
                if (!root.empty()) {
                    if (!fs::path(root).is_absolute() || !fs::is_directory(root))
                        throw Error(_("Choose an existing folder with an absolute path."));
                    self->session.grant_files(root);
                }
                self->session.writable = active(edits);
                self->session.printers = active(printer);
                self->granted          = true;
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
                auto& w        = share->window;
                auto  call     = request(buffer);
                auto  name     = call.at("name").get<std::string>();
                auto& a        = call.at("arguments");
                auto  action   = a.value("action", "");
                bool  query    = name == "printer_request" && (action == "discover" || action == "check" || action == "status");
                bool  mutating = !catalog().at(name).at("annotations").at("readOnlyHint").get<bool>();
                if (query && (w.busy || w.closing || (action != "status" && unavailable(w))))
                    throw Error("Finish the current window action before querying printers.");
                if ((mutating || name == "job_status") && !query && unavailable(w))
                    throw Error("Window busy or a dialog is open. Finish the current action first.");
                if (name == "edit_preview" || name == "render_view" || name == "model_inspect" || name == "pick_surface" ||
                    name == "project_open" || name == "viewer_open" || name == "project_save" || name == "export_file" ||
                    name == "slice_inspect" || query) {
                    struct Work
                    {
                        Ref         client;
                        Json        call;
                        History     snapshot;
                        Results     results;
                        std::string hosts;
                        bool        query;
                        Json        response;
                    };
                    auto work =
                        new Work{shared_from_this(), std::move(call), w.history.snapshot(), w.results, w.printer_addresses, query, {}};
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
                                w.history.open(std::move(work->snapshot.project));
                                w.history.commit(w.project());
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
                            if (work.query)
                                work.response = work.client->reports(work.hosts, work.call.at("arguments"));
                            else
                                work.response = work.client->session.execute(work.call, work.snapshot, work.results);
                        } catch (const std::exception& e) {
                            work.response = {{"error", e.what()}};
                        }
                        g_task_return_boolean(task, true);
                    });
                    return;
                }
                auto generation = w.history.generation();
                auto result     = session.execute(call, w.history, w.results);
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
        require(path.string().size() < 108, "Runtime path too long.");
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
                             self->client = std::make_shared<Client>(self->shared_from_this(), socket);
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

void Window::bind_sharing()
{
    auto stop = gtk_button_new_from_icon_name("network-transmit-receive-symbolic");
    gtk_widget_set_tooltip_text(stop, _("Stop Sharing with Agents"));
    gtk_widget_set_visible(stop, false);
    adw_header_bar_pack_start(ADW_HEADER_BAR(get("header")), stop);
    auto disable = [this, stop] {
        sharing.reset();
        gtk_widget_set_visible(stop, false);
        toast(_("Sharing stopped"));
    };
    clicked(stop, disable);
    action("share-agent", nullptr, [this, stop, disable] {
        if (sharing) {
            disable();
            return;
        }
        auto next = std::make_shared<Sharing>(*this);
        next->start();
        sharing = next;
        gtk_widget_set_visible(stop, true);
        info(_("Share with an Agent"), std::string(_("Select this window ID in your agent, then allow the connection here. Use the network "
                                                     "button in the header to stop sharing.")) +
                                           "\n\n" + next->id);
    });
    g_menu_append(G_MENU(get("menu")), _("Agent Sharing…"), "win.share-agent");
}
} // namespace SlicerKlein::Gnome
