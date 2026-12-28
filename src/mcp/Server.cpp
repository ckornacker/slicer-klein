// Use the SDK wire types without its stateful initialize gate. July 2026 clients
// can call methods directly and send capabilities on every request.
#include "Connection.hpp"
#include <cxxmcp/protocol/serialization.hpp>
#include <condition_variable>
#include <csignal>
#include <deque>
#include <functional>
#include <iostream>
#include <mutex>
#include <chrono>
#include <thread>

namespace {
using namespace mcp::protocol;
using namespace SlicerKlein::App::Automation;
constexpr auto version = "2026-07-28", version_key = "io.modelcontextprotocol/protocolVersion",
               caps_key = "io.modelcontextprotocol/clientCapabilities";
const Json docs         = {{"klein://docs/capabilities", "Modeling and slicing guide"},
                           {"klein://project/summary", "Current project"},
                           {"klein://profiles/installed", "Installed printer profiles"}};
const Json prompts = {{"design", "Inspect the project and capabilities. Draft the requested model in millimetres. Inspect bounds, contact "
                                 "and multiple views. Commit one undo step and save an editable copy."},
                      {"review_slice", "Check the machine, material and plate issues. Slice, poll the job, inspect warnings and render the "
                                       "first and final layers. Explain uncertainties before requesting supervised print review."}};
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
    data["_meta"]["io.modelcontextprotocol/serverInfo"] = {{"name", "slicer-klein"}, {"version", "1.0.0"}};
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
JsonRpcResponse dispatch(Connection& connection, const JsonRpcRequest& req, const std::function<void(JsonRpcNotification)>& notify)
{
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
        return success(req,
                       {{"supportedVersions", {version}},
                        {"capabilities", {{"tools", Json::object()}, {"resources", Json::object()}, {"prompts", Json::object()}}},
                        {"instructions", "Begin with capabilities and project_inspect. Use capabilities(op) before edit_preview and "
                                         "edit_commit. Coordinates in mm. Inspect render_view images and poll job_status. Private projects "
                                         "last until exit. Printing requires human review in a shared window."}},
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
        return success(req,
                       {{"resourceTemplates", Json::array({Json{{"name", "Edit schema"},
                                                                {"uriTemplate", "klein://docs/operations/{op}"},
                                                                {"mimeType", "application/json"}},
                                                           Json{{"name", "Slice layer"},
                                                                {"uriTemplate", "klein://slices/{id}/layers/{layer}"},
                                                                {"mimeType", "application/json"}}})}},
                       true);
    }
    if (method != "resources/read" && method != "tools/call")
        return fail(req, -32601, "Unknown method");
    std::string name, uri;
    Json        args = Json::object();
    if (method == "resources/read") {
        uri                    = p.at("uri").get<std::string>();
        std::string operations = "klein://docs/operations/", slices = "klein://slices/";
        if (uri == "klein://docs/capabilities")
            name = "capabilities";
        else if (uri == "klein://project/summary")
            name = "project_inspect";
        else if (uri == "klein://profiles/installed")
            name = "profiles_list";
        else if (uri.rfind(operations, 0) == 0) {
            name       = "capabilities";
            args["op"] = uri.substr(operations.size());
        } else if (uri.rfind(slices, 0) == 0 && uri.find("/layers/") != uri.npos) {
            auto pos = uri.find("/layers/");
            auto n   = uri.substr(pos + 8);
            if (n.empty() || n.size() > 9 || n.find_first_not_of("0123456789") != n.npos)
                return fail(req, -32002, "Invalid layer URI");
            name = "slice_inspect";
            args = {{"slice_id", uri.substr(slices.size(), pos - slices.size())}, {"layer", std::stoi(n)}};
        } else
            return fail(req, -32002, "Unknown resource");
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
    auto data = Json::parse(connection.invoke(Json{{"version", 1}, {"name", name}, {"arguments", args}}.dump()));
    progress(1);
    bool error = data.contains("error");
    if (!uri.empty()) {
        if (error)
            return fail(req, -32002, data.at("error"));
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

// Serialize document commands while allowing cancellation and ping during a
// long operation. Slicing has a separate worker and an explicit job lifetime.
class Server
{
    Connection                            connection;
    std::mutex                            mutex;
    std::condition_variable               ready;
    std::deque<JsonRpcRequest>            queue;
    std::optional<RequestId>              running;
    bool                                  cancelled = false, done = false;
    std::chrono::steady_clock::time_point next_call{};
    std::thread                           worker;
    void                                  run()
    {
        std::unique_lock lock(mutex);
        for (;;) {
            ready.wait(lock, [&] { return done || !queue.empty(); });
            if (done && queue.empty())
                break;
            auto req = std::move(queue.front());
            queue.pop_front();
            running   = req.id;
            cancelled = false;
            connection.reset_cancel();
            lock.unlock();
            // Bound sustained calls even for clients that pipeline tiny requests.
            std::this_thread::sleep_until(next_call);
            next_call     = std::chrono::steady_clock::now() + std::chrono::milliseconds(4);
            auto response = handle(req);
            lock.lock();
            if (!cancelled)
                send(std::move(response));
            running.reset();
        }
    }
    JsonRpcResponse handle(const JsonRpcRequest& req)
    {
        try {
            return dispatch(connection, req, [&](JsonRpcNotification progress) {
                // A cancellation closes both the response and progress streams for this ID.
                std::lock_guard lock(mutex);
                if (!cancelled && !done && running == req.id)
                    send(std::move(progress));
            });
        } catch (const Json::exception&) {
            return fail(req, -32602, "Invalid request parameters");
        } catch (const std::exception&) {
            return fail(req, -32603, "Server could not complete the request");
        }
    }

public:
    explicit Server(const std::string& root) : connection(root), worker([this] { run(); }) {}
    ~Server()
    {
        {
            std::lock_guard lock(mutex);
            done = true;
            queue.clear();
            if (running) {
                cancelled = true;
                connection.cancel();
            }
        }
        ready.notify_one();
        worker.join();
    }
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
                if (running && matches(*running)) {
                    cancelled = true;
                    connection.cancel();
                } else
                    for (auto it = queue.begin(); it != queue.end(); ++it)
                        if (matches(it->id)) {
                            queue.erase(it);
                            break;
                        }
                return;
            }
            auto req = std::get_if<JsonRpcRequest>(&*parsed);
            if (!req)
                return;
            if (running == req->id || std::any_of(queue.begin(), queue.end(), [&](auto& other) { return other.id == req->id; }))
                return error(-32600, "Duplicate active request ID");
            if (req->method != "tools/call" && req->method != "resources/read") {
                lock.unlock();
                send(handle(*req));
                return;
            }
            if (queue.size() >= 16) {
                send(fail(*req, -32603, "Request queue full"));
                return;
            }
            queue.push_back(std::move(*req));
            ready.notify_one();
        } catch (const std::exception&) {
            error(-32600, "Invalid request");
        }
    }
};
} // namespace
int main(int argc, char** argv)
{
    if (argc != 1 && (argc != 3 || std::string(argv[1]) != "--root")) {
        std::cerr << "Usage: slicer-klein-mcp [--root DIRECTORY]\n";
        return 2;
    }
    std::signal(SIGPIPE, SIG_IGN);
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
