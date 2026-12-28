// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-FileCopyrightText: 2026 Nino Bondonno
// SPDX-License-Identifier: GPL-3.0-or-later AND MIT
#include "Network.hpp"
#include <libsoup/soup.h>
#include <chrono>

namespace SlicerKlein::App::Lan {
namespace {
using namespace std::chrono_literals;
class Offer
{
    std::unique_ptr<SoupServer, decltype(&g_object_unref)> server{soup_server_new(nullptr, nullptr), g_object_unref};
    std::string                                            host, path;
    std::shared_ptr<const std::string>                     bytes;
    const Progress&                                        progress;
    SoupServerMessage*                                     transfer = nullptr;
    bool                                                   claimed  = false;
    size_t                                                 sent = 0, percent = 0;

    static void send(SoupServer*, SoupServerMessage* message, const char* path, GHashTable*, gpointer data)
    {
        auto& self    = *static_cast<Offer*>(data);
        auto  headers = soup_server_message_get_response_headers(message);
        soup_message_headers_replace(headers, "Connection", "close");
        auto request = soup_server_message_get_request_headers(message);
        auto remote  = soup_server_message_get_remote_host(message);
        if (!remote || remote != self.host || self.claimed) {
            soup_server_message_set_status(message, SOUP_STATUS_FORBIDDEN, nullptr);
            return;
        }
        if (!path || path != self.path || g_uri_get_query(soup_server_message_get_uri(message)) ||
            g_strcmp0(soup_server_message_get_method(message), "GET") || soup_message_headers_get_one(request, "Range") ||
            soup_message_headers_get_content_length(request) != 0 || soup_message_headers_get_one(request, "Transfer-Encoding")) {
            soup_server_message_set_status(message, SOUP_STATUS_NOT_FOUND, nullptr);
            return;
        }
        self.claimed = true;
        soup_server_message_set_status(message, SOUP_STATUS_OK, nullptr);
        self.transfer = SOUP_SERVER_MESSAGE(g_object_ref(message));
        // Retain the reviewed preview until libsoup releases the last body chunk.
        auto owner                = new std::shared_ptr<const std::string>(self.bytes);
        g_autoptr(GBytes) content = g_bytes_new_with_free_func(
            self.bytes->data(), self.bytes->size(), [](gpointer p) { delete static_cast<std::shared_ptr<const std::string>*>(p); }, owner);
        soup_message_headers_set_content_type(headers, "application/octet-stream", nullptr);
        auto body = soup_server_message_get_response_body(message);
        soup_message_body_append_bytes(body, content);
        soup_message_body_complete(body);
        g_signal_connect(message, "wrote-body-data", G_CALLBACK(+[](SoupServerMessage*, guint n, gpointer p) {
                             auto& o = *static_cast<Offer*>(p);
                             o.sent += n;
                             auto next = 100 * o.sent / o.bytes->size();
                             if (next > o.percent) {
                                 o.percent = next;
                                 if (o.progress)
                                     o.progress(next);
                             }
                         }),
                         data);
        g_signal_connect(message, "wrote-body", G_CALLBACK(+[](SoupServerMessage*, gpointer p) {
                             auto& o    = *static_cast<Offer*>(p);
                             o.complete = o.sent == o.bytes->size();
                         }),
                         data);
    }

public:
    std::string url;
    bool        complete = false;
    Offer(const std::string& address, const std::string& filename, const std::shared_ptr<const std::string>& body, const Progress& notify)
        : host(address), path("/" + random_id(32) + "/" + filename), bytes(body), progress(notify)
    {
        auto local                     = local_ip(host);
        g_autoptr(GSocketAddress) bind = g_inet_socket_address_new_from_string(local.c_str(), 0);
        soup_server_add_early_handler(server.get(), nullptr, send, this, nullptr);
        require(soup_server_listen(server.get(), bind, SoupServerListenOptions(0), nullptr));
        auto listeners = soup_server_get_uris(server.get());
        int  port      = listeners ? g_uri_get_port(static_cast<GUri*>(listeners->data)) : 0;
        g_slist_free_full(listeners, reinterpret_cast<GDestroyNotify>(g_uri_unref));
        require(port > 0);
        url = "http://" + local + ":" + std::to_string(port) + path;
    }
    ~Offer()
    {
        if (transfer) {
            g_signal_handlers_disconnect_by_data(transfer, this);
            g_clear_object(&transfer);
        }
        soup_server_remove_handler(server.get(), nullptr);
        soup_server_disconnect(server.get());
    }
};

// Once a write might have reached the printer, every unconfirmed outcome
// means "check the printer", even if the broker went away during publish.
template<class Confirm>
Report issue(Session&           session,
             GCancellable*      stop,
             const std::string& action,
             const Json&        data,
             int                seconds,
             Confirm            confirmed,
             GMainContext*      context = nullptr)
{
    check_cancelled(stop);
    try {
        session.command("print", action, data);
        auto query    = Clock::now() + 250ms;
        auto deadline = Clock::now() + std::chrono::seconds(seconds);
        while (Clock::now() < deadline) {
            // Bound each batch so HTTP traffic cannot starve the MQTT loop.
            for (int i = 0; context && i < 64 && g_main_context_iteration(context, false); ++i) {}
            check_cancelled(stop);
            session.poll(context && g_main_context_pending(context) ? 0 : 10);
            auto& state = session.state();
            if (state.refusal && !(action == "stop" && state.refusal == 10601))
                throw Problem{Error::Refused, state.refusal};
            if (confirmed(state))
                return state.report();
            if (Clock::now() >= query) {
                session.query("info");
                query = Clock::now() + 1s;
            }
        }
    } catch (const Problem& error) {
        if (error.reason == Error::Refused)
            throw;
    } catch (...) {}
    throw Problem{Error::Uncertain};
}
} // namespace

Report start(Session& session, const PrintRequest& request, GCancellable* stop, const Progress& progress)
{
    validate_slice(request);
    auto digest = checksum(*request.gcode, true);
    session.refresh(stop, &request);
    auto mapping  = session.state().mapping(request);
    auto filename = "Plate" + random_id(10) + ".gcode";
    // Only dispatch the HTTP server while waiting for confirmation. Iterating
    // the service queue here could re-enter a command or release its session.
    g_autoptr(GMainContext) context    = g_main_context_new();
    g_autoptr(GMainContextPusher) push = g_main_context_pusher_new(context);
    Offer offer(request.device.address, filename, request.gcode, progress);
    Json  data = {{"taskid", "-1"},
                  {"url", offer.url},
                  {"md5", digest},
                  {"filesize", request.gcode->size()},
                  {"filename", filename},
                  {"filepath", "/"},
                  {"filetype", 0},
                  {"project_type", 1},
                  {"file_key", ""},
                  {"file_name", ""},
                  {"task_settings", {{"ai_detect", 0}, {"camera_timelapse", 0}}},
                  {"ams_settings", mapping}};
    return issue(
        session, stop, "start", data, 120,
        [&](const State& state) { return offer.complete && state.started(filename) && !state.validate(request.device).error; }, context);
}

Report control(Session& session, const Control& request, GCancellable* stop)
{
    session.refresh(stop);
    auto& state = session.state();
    require(state.can_control(request), Error::Changed);
    auto action  = request.action == Action::Stop ? "stop" : request.action == Action::Pause ? "pause" : "resume";
    auto desired = request.action == Action::Stop ? Status::Idle : request.action == Action::Pause ? Status::Paused : Status::Printing;
    auto count   = state.project_count;
    return issue(session, stop, action, {{"taskid", state.task_id()}}, 10, [&](const State& updated) {
        if (updated.project_count == count)
            return false;
        auto current = updated.validate(request.device);
        return current.status == desired && (request.action == Action::Stop || current.task == request.task);
    });
}
} // namespace SlicerKlein::App::Lan
