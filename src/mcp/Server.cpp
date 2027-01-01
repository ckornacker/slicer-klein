// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// Use the SDK wire types without its stateful initialize gate. July 2026 clients
// can call methods directly and send capabilities on every request.
#include "Connection.hpp"
#ifdef __APPLE__
#include "application/MacBundle.hpp"
#endif
#include <cxxmcp/protocol/serialization.hpp>
#include <glib.h>
#include <algorithm>
#include <condition_variable>
#include <csignal>
#include <deque>
#include <functional>
#include <iostream>
#include <mutex>
#include <chrono>
#include <clocale>
#include <string_view>
#include <thread>
#include <vector>

namespace {
using namespace mcp::protocol;
using namespace SlicerKlein::App::Automation;
constexpr auto version = "2026-07-28", version_key = "io.modelcontextprotocol/protocolVersion",
               caps_key               = "io.modelcontextprotocol/clientCapabilities";
constexpr std::string_view workspaces = "klein://workspaces/";
const Json                 docs       = {{"klein://docs/capabilities", "Modeling and slicing guide"}};
const Json                 templates  = {{"klein://docs/operations/{op}", "Edit schema"},
                                         {"klein://docs/guides/{topic}", "Workflow guide"},
                                         {"klein://workspaces/{workspace_id}/project/summary", "Current project"},
                                         {"klein://workspaces/{workspace_id}/profiles/installed", "Installed printer profiles"},
                                         {"klein://workspaces/{workspace_id}/slices/{id}/layers/{layer}", "Slice layer"}};
const Json                 prompts =
    {{"design", "Use workspace_create for a new project or instance_attach for a shared window. Pass workspace_id on each project call. "
                "Inspect the project and capabilities. Draft the requested model in millimetres. Inspect bounds, contact "
                "and multiple views. Commit one undo step and save an editable copy."},
     {"review_slice", "Use the requested workspace_id or attach to the chosen shared window. Check the machine, material and plate issues. "
                      "Slice, poll the job, inspect warnings and render the first and final layers. "
                      "Explain uncertainties before requesting supervised print review."}};

// Extract the same workspace key for tool calls and resource reads. Invalid
// requests still go through normal validation and cannot target another ID.
std::string workspace_key(const JsonRpcRequest& req)
{
    auto& p = req.params;
    if (req.method == "tools/call" && p.contains("arguments")) {
        auto& args = p.at("arguments");
        if (args.contains("workspace_id") && args.at("workspace_id").is_string())
            return args.at("workspace_id").get<std::string>();
    }
    if (req.method == "resources/read" && p.contains("uri") && p.at("uri").is_string()) {
        auto uri = p.at("uri").get<std::string>();
        if (uri.rfind(workspaces, 0) == 0) {
            auto end = uri.find('/', workspaces.size());
            if (end != uri.npos)
                return uri.substr(workspaces.size(), end - workspaces.size());
        }
    }
    return {};
}

struct Call
{
    JsonRpcRequest   request;
    std::string      key, opened;
    std::atomic_bool cancelled{false};
    explicit Call(JsonRpcRequest req) : request(std::move(req)), key(workspace_key(request)) {}
};

std::mutex output;
void       send(JsonRpcMessage message)
{
    auto encoded = serialize_message(message);
    if (!encoded)
        throw std::runtime_error("MCP serialization failed");
    std::lock_guard<std::mutex> lock(output);
    std::cout << *encoded << '\n' << std::flush;
}
JsonRpcResponse success(const JsonRpcRequest& req, Json data, bool cache = false)
{
    data["resultType"]                                  = "complete";
    data["_meta"]["io.modelcontextprotocol/serverInfo"] = {{"name", "slicer-klein"}, {"version", catalog_version()}};
    if (cache) {
        data["ttlMs"]      = 0;
        data["cacheScope"] = "private";
    }
    return make_response(req.id, std::move(data));
}
JsonRpcResponse fail(const JsonRpcRequest& req, int code, const std::string& msg)
{
    return make_error_response(req.id, make_error(code, msg));
}
JsonRpcResponse dispatch(Connection& connection, Call& call, const std::function<void(JsonRpcNotification)>& notify)
{
    const auto&       req    = call.request;
    auto&             method = req.method;
    static const Json tools  = Json::parse(definitions());
    auto&             p      = req.params;
    auto&             meta   = req.meta;
    if (method == "initialize")
        return fail(req, -32601, "Use MCP 2026-07-28 with per-request metadata and server/discover");
    if (!meta || !meta->contains(version_key) || !meta->at(version_key).is_string() || !meta->contains(caps_key) ||
        !meta->at(caps_key).is_object())
        return fail(req, -32602, "Missing or invalid MCP request metadata");
    if (meta->at(version_key) != version)
        return make_error_response(req.id, make_error(-32022, "Unsupported protocol version",
                                                      Json{{"requested", meta->at(version_key)}, {"supported", {version}}}));
    constexpr auto identity = "io.modelcontextprotocol/clientInfo";
    if (meta->contains(identity)) {
        auto& info = meta->at(identity);
        if (!info.is_object() || !info.contains("name") || !info.at("name").is_string() || !info.contains("version") ||
            !info.at("version").is_string())
            return fail(req, -32602, "Invalid client info");
    }
    if (meta->contains("progressToken") && !meta->at("progressToken").is_string() && !meta->at("progressToken").is_number_integer())
        return fail(req, -32602, "Invalid progress token");
    if (method == "server/discover")
        return success(
            req,
            {{"supportedVersions", {version}},
             {"capabilities", {{"tools", Json::object()}, {"resources", Json::object()}, {"prompts", Json::object()}}},
             {"instructions",
              "Use Klein to 3D print a part, design printable models, slice STL/3MF for Anycubic Kobra printers or inspect G-code. "
              "Start with capabilities. Use workspace_create for a private project or instances_list to find shared windows. "
              "Use instance_attach to request access to the chosen window. "
              "Pass workspace_id to project calls. Use project_inspect, capabilities(topic) for guides and capabilities(op) "
              "before edit_preview. Render drafts before edit_commit. Poll job_status. Save before closing. "
              "Prefer print_request_review. print_start_unattended starts immediately with a one-use GTK grant. Never auto-retry."}},
            true);
    if (method == "ping")
        return success(req, Json::object());
    if (p.contains("cursor") && p.at("cursor") != "")
        return fail(req, -32602, "Unknown cursor");
    if (method == "tools/list") {
        Json items = Json::array();
        for (auto& tool : tools)
            items.push_back(tool);
        return success(req, {{"tools", items}}, true);
    }
    if (method == "prompts/list") {
        Json items = Json::array();
        for (auto& it : prompts.items())
            items.push_back({{"name", it.key()}, {"description", it.value()}});
        return success(req, {{"prompts", items}}, true);
    }
    if (method == "prompts/get") {
        auto key = p.at("name").get<std::string>();
        if (!prompts.contains(key))
            return fail(req, -32602, "Unknown prompt");
        return success(req,
                       {{"messages", Json::array({Json{{"role", "user"}, {"content", {{"type", "text"}, {"text", prompts.at(key)}}}}})}},
                       true);
    }
    if (method == "resources/list") {
        Json items = Json::array();
        for (auto& it : docs.items())
            items.push_back({{"name", it.value()}, {"uri", it.key()}, {"mimeType", "application/json"}});
        return success(req, {{"resources", items}}, true);
    }
    if (method == "resources/templates/list") {
        Json items = Json::array();
        for (auto& it : templates.items())
            items.push_back({{"name", it.value()}, {"uriTemplate", it.key()}, {"mimeType", "application/json"}});
        return success(req, {{"resourceTemplates", items}}, true);
    }
    if (method != "resources/read" && method != "tools/call")
        return fail(req, -32601, "Unknown method");
    std::string name, uri;
    Json        args = Json::object();
    if (method == "resources/read") {
        uri                          = p.at("uri").get<std::string>();
        const std::string operations = "klein://docs/operations/";
        const std::string guides     = "klein://docs/guides/";
        if (uri == "klein://docs/capabilities")
            name = "capabilities";
        else if (uri.rfind(operations, 0) == 0) {
            name       = "capabilities";
            args["op"] = uri.substr(operations.size());
        } else if (uri.rfind(guides, 0) == 0) {
            name          = "capabilities";
            args["topic"] = uri.substr(guides.size());
        } else if (!call.key.empty()) {
            args["workspace_id"] = call.key;
            auto path            = uri.substr(workspaces.size() + call.key.size() + 1);
            if (path == "project/summary")
                name = "project_inspect";
            else if (path == "profiles/installed")
                name = "profiles_list";
            else if (path.rfind("slices/", 0) == 0 && path.find("/layers/", 7) != path.npos) {
                auto pos = path.find("/layers/", 7);
                auto n   = path.substr(pos + 8);
                if (n.empty() || n.size() > 9 || n.find_first_not_of("0123456789") != n.npos)
                    return fail(req, -32602, "Invalid layer URI");
                name             = "slice_inspect";
                args["slice_id"] = path.substr(7, pos - 7);
                args["layer"]    = std::stoi(n);
            }
        }
        if (name.empty())
            return fail(req, -32602, "Unknown resource");
    } else {
        name = p.at("name").get<std::string>();
        if (!tools.contains(name))
            return fail(req, -32602, "Unknown tool");
        args = p.value("arguments", Json::object());
        if (!args.is_object())
            return fail(req, -32602, "Expected arguments object");
    }
    auto progress = [&](int n) {
        if (!meta->contains("progressToken"))
            return;
        auto& token = meta->at("progressToken");
        if (token.is_string() || token.is_number_integer())
            notify(
                make_notification("notifications/progress", {{"progressToken", token}, {"progress", n}, {"total", 1}, {"message", name}}));
    };
    progress(0);
    auto data = Json::parse(
        connection.invoke(Json{{"version", bridge_version}, {"name", name}, {"arguments", args}}.dump(), call.cancelled));
    if ((name == "workspace_create" || name == "instance_attach") && !data.contains("error"))
        call.opened = data.at("workspace_id").get<std::string>();
    progress(1);
    bool error = data.contains("error");
    if (!uri.empty()) {
        if (error)
            return fail(req, -32602, data.at("error"));
        return success(req, {{"contents", Json::array({Json{{"uri", uri}, {"mimeType", "application/json"}, {"text", data.dump()}}})}},
                       true);
    }
    Json blocks = Json::array();
    if (data.contains("png")) {
        blocks.push_back({{"type", "image"}, {"mimeType", "image/png"}, {"data", std::move(data["png"])}});
        data.erase("png");
    }
    Json structured = {{"data", std::move(data)}};
    blocks.insert(blocks.begin(), Json{{"type", "text"}, {"text", structured.dump()}});
    return success(req, {{"structuredContent", std::move(structured)}, {"content", std::move(blocks)}, {"isError", error}});
}

// Run independent workspaces in parallel, preserving arrival order for each
// workspace. Slicing has a separate worker and an explicit job lifetime.
class Server
{
    Connection                            connection;
    std::mutex                            mutex;
    std::condition_variable               ready;
    std::deque<std::unique_ptr<Call>>     queue;
    std::vector<Call*>                    active;
    bool                                  done = false;
    std::chrono::steady_clock::time_point next_call{};
    std::vector<std::thread>              workers;

    auto available()
    {
        return std::find_if(queue.begin(), queue.end(), [&](auto& call) {
            return call->key.empty() || std::none_of(active.begin(), active.end(), [&](auto running) { return running->key == call->key; });
        });
    }
    void run()
    {
        std::unique_lock lock(mutex);
        for (;;) {
            ready.wait(lock, [&] { return done || available() != queue.end(); });
            if (done)
                return;
            auto it   = available();
            auto call = std::move(*it);
            queue.erase(it);
            active.push_back(call.get());
            auto start = std::max(next_call, std::chrono::steady_clock::now());
            next_call  = start + std::chrono::milliseconds(4);
            lock.unlock();
            std::this_thread::sleep_until(start);
            auto response = handle(*call);
            lock.lock();
            if (!call->cancelled)
                send(std::move(response));
            else if (!call->opened.empty())
                connection.abandon(call->opened);
            active.erase(std::find(active.begin(), active.end(), call.get()));
            ready.notify_all();
        }
    }
    JsonRpcResponse handle(Call& call)
    {
        try {
            return dispatch(connection, call, [&](JsonRpcNotification progress) {
                std::lock_guard lock(mutex);
                if (!call.cancelled && !done)
                    send(std::move(progress));
            });
        } catch (const Json::exception&) {
            return fail(call.request, -32602, "Invalid request parameters");
        } catch (const std::exception&) {
            return fail(call.request, -32603, "Server could not complete the request");
        }
    }
    void shutdown()
    {
        {
            std::lock_guard lock(mutex);
            done = true;
            queue.clear();
            for (auto call : active)
                call->cancelled = true;
        }
        ready.notify_all();
        for (auto& worker : workers)
            worker.join();
    }

public:
    explicit Server(const std::string& root) : connection(root)
    {
        try {
            for (int i = 0; i < 4; ++i)
                workers.emplace_back([this] { run(); });
        } catch (...) {
            shutdown();
            throw;
        }
    }
    ~Server() { shutdown(); }
    void line(const std::string& bytes)
    {
        auto error = [](int code, const char* text) { send(make_error_response(std::nullopt, make_error(code, text))); };
        if (bytes.size() > request_limit)
            return error(-32600, "Message too large");
        try {
            // Limit nesting before the SDK constructs its DOM.
            auto raw = Json::parse(
                bytes,
                [](int depth, auto, auto&) {
                    if (depth > 32)
                        throw std::invalid_argument("depth");
                    return true;
                },
                false);
            if (raw.is_discarded())
                return error(-32700, "Invalid JSON");
            if (raw.is_object() && raw.contains("id") && raw.at("id").is_number_unsigned() &&
                raw.at("id").get<uint64_t>() > uint64_t(INT64_MAX))
                return error(-32600, "Request ID out of range");
            auto parsed = parse_message(bytes);
            if (!parsed) {
                if (raw.is_object() && raw.contains("method") && raw.contains("id") &&
                    (raw.at("id").is_string() || raw.at("id").is_number_integer()) && raw.value("jsonrpc", "") == "2.0") {
                    RequestId id = raw.at("id").is_string() ? RequestId(raw.at("id").get<std::string>()) :
                                                              RequestId(raw.at("id").get<int64_t>());
                    send(make_error_response(id, make_error(-32602, "Invalid parameters")));
                    return;
                }
                return error(-32600, "Invalid request");
            }
            std::unique_lock lock(mutex);
            if (auto note = std::get_if<JsonRpcNotification>(&*parsed)) {
                if (note->method != "notifications/cancelled" || !note->params.contains("requestId"))
                    return;
                auto matches = [&](auto& id) { return std::visit([&](auto& value) { return note->params.at("requestId") == value; }, id); };
                for (auto call : active)
                    if (matches(call->request.id)) {
                        call->cancelled = true;
                        return;
                    }
                for (auto it = queue.begin(); it != queue.end(); ++it)
                    if (matches((*it)->request.id)) {
                        queue.erase(it);
                        break;
                    }
                return;
            }
            auto req = std::get_if<JsonRpcRequest>(&*parsed);
            if (!req)
                return;
            auto duplicate = [&](auto& other) { return other->request.id == req->id; };
            if (std::any_of(active.begin(), active.end(), duplicate) || std::any_of(queue.begin(), queue.end(), duplicate))
                return error(-32600, "Duplicate active request ID");
            if (req->method != "tools/call" && req->method != "resources/read") {
                lock.unlock();
                Call call(std::move(*req));
                send(handle(call));
                return;
            }
            if (queue.size() >= 16) {
                send(fail(*req, -32603, "Request queue full"));
                return;
            }
            queue.push_back(std::make_unique<Call>(std::move(*req)));
            ready.notify_one();
        } catch (const std::exception&) {
            error(-32600, "Invalid request");
        }
    }
};
} // namespace
int main(int argc, char** argv)
{
#ifdef __APPLE__
    SlicerKlein::App::MacBundle::setup();
#endif
    if (argc != 1 && (argc != 3 || std::string(argv[1]) != "--root")) {
        std::cerr << "Usage: slicer-klein-mcp [--root DIRECTORY]\n";
        return 2;
    }
    std::signal(SIGPIPE, SIG_IGN);
    // libarchive converts the names in a 3MF file to the character set of the
    // locale. Clients often start the server without one.
    if (!std::setlocale(LC_CTYPE, "C.UTF-8"))
        std::setlocale(LC_CTYPE, "en_US.UTF-8");
    // GLib prints debug messages to stdout by default. Reserve it for the protocol.
    g_log_writer_default_set_use_stderr(true);
    std::cin.tie(nullptr);
    try {
        Server      server(argc == 3 ? argv[2] : "");
        std::string line;
        char        ch;
        while (std::cin.get(ch)) {
            if (ch == '\n') {
                server.line(line);
                line.clear();
            } else if (line.size() <= request_limit)
                line += ch;
        }
        if (!line.empty())
            server.line(line);
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
