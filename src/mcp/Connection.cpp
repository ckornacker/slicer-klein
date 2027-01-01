// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "Connection.hpp"
#include "Automation.hpp"
#include "application/Anycubic.hpp"
#include <arpa/inet.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <mutex>
#include <poll.h>
#ifdef __APPLE__
#include <fcntl.h>
#include <stdlib.h>
#else
#include <sys/random.h>
#endif
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace SlicerKlein::App::Automation {
std::string definitions() { return catalog().dump(); }
std::string catalog_version()
{
    static const std::string version = [] {
        g_autofree char* digest = g_compute_checksum_for_string(G_CHECKSUM_SHA256, definitions().c_str(), -1);
        return "1.1.0+" + std::string(digest, 12);
    }();
    return version;
}
static const char* runtime_directory()
{
    auto path = g_getenv("XDG_RUNTIME_DIR");
#ifdef __APPLE__
    // Finder and MCP clients may inherit different TMPDIR values. Use the
    // same private OS directory even when the client strips the environment.
    if (!path || !*path) {
        static const std::string directory = [] {
            char buffer[sizeof(sockaddr_un::sun_path)];
            auto size = confstr(_CS_DARWIN_USER_TEMP_DIR, buffer, sizeof buffer);
            return size && size <= sizeof buffer ? std::string(buffer) : std::string{};
        }();
        return directory.empty() ? nullptr : directory.c_str();
    }
#endif
    return path;
}
std::string runtime()
{
    auto path = runtime_directory();
    require(path && fs::path(path).is_absolute(), "No private desktop runtime.");
    auto check = [](const fs::path& path) {
        struct stat st{};
        require(!lstat(path.c_str(), &st) && S_ISDIR(st.st_mode) && st.st_uid == getuid() && !(st.st_mode & 0077),
                "Unsafe runtime directory.");
    };
    check(path);
    auto dir = fs::path(path) / "klein-mcp";
    require(mkdir(dir.c_str(), 0700) == 0 || errno == EEXIST, "Cannot create runtime directory.");
    check(dir);
    return dir.string();
}
int peer_pid(int socket)
{
#ifdef __APPLE__
    uid_t     uid;
    gid_t     gid;
    pid_t     pid;
    socklen_t n = sizeof pid;
    return getpeereid(socket, &uid, &gid) == 0 && uid == getuid() && getsockopt(socket, SOL_LOCAL, LOCAL_PEERPID, &pid, &n) == 0 ? pid : -1;
#else
    ucred     credentials{};
    socklen_t n = sizeof credentials;
    return getsockopt(socket, SOL_SOCKET, SO_PEERCRED, &credentials, &n) == 0 && credentials.uid == getuid() ? credentials.pid : -1;
#endif
}
namespace {
// A stdio client may multiplex unrelated conversations. A workspace ID
// authorizes access to its project, so never enumerate or predict these IDs.
std::string workspace_id()
{
    unsigned char bytes[workspace_id_size / 2];
#ifdef __APPLE__
    arc4random_buf(bytes, sizeof bytes);
#else
    ssize_t count;
    do {
        count = getrandom(bytes, sizeof bytes, 0);
    } while (count < 0 && errno == EINTR);
    require(count == sizeof bytes, "Cannot allocate a workspace ID.");
#endif
    constexpr char digits[] = "0123456789abcdef";
    std::string    id;
    for (auto byte : bytes) {
        id += digits[byte >> 4];
        id += digits[byte & 15];
    }
    return id;
}

int connect_window(int& fd, const std::string& path, int type)
{
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    require(path.size() < sizeof address.sun_path, "Runtime path too long.");
    memcpy(address.sun_path, path.c_str(), path.size() + 1);
#ifdef __APPLE__
    address.sun_len = sizeof address;
    fd              = socket(AF_UNIX, type, 0);
    require(fd >= 0 && fcntl(fd, F_SETFD, FD_CLOEXEC) == 0 && fcntl(fd, F_SETFL, O_NONBLOCK) == 0, "Cannot open the local connection.");
#else
    fd = socket(AF_UNIX, type | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    require(fd >= 0, "Cannot open the local connection.");
#endif
    return connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof address) == 0 ? 0 : errno;
}

bool live_window(const fs::path& path)
{
    // Connecting a stream would open the approval dialog. On Linux and macOS
    // a datagram probe gets EPROTOTYPE for a live stream and ECONNREFUSED for a stale path.
    g_autofd int fd    = -1;
    int          error = connect_window(fd, path.native(), SOCK_DGRAM);
    require(error != EPERM && error != EACCES, "Cannot check shared windows. Allow local connections and try again.");
    return error == EPROTOTYPE;
}

struct Workspace
{
    History history;
    Results results;
    Session session;
    int     fd = -1;
    ~Workspace()
    {
        if (fd >= 0)
            close(fd);
    }
    void attach(const std::string& instance)
    {
        require(g_uuid_string_is_valid(instance.c_str()), "Choose a shared instance ID.");
        require(connect_window(fd, runtime() + "/" + instance, SOCK_STREAM) == 0 && peer_pid(fd) > 0, "Shared window unavailable.");
    }
    void transfer(char* bytes, size_t count, bool writing, const std::atomic_bool& stop)
    {
        auto deadline = Clock::now() + std::chrono::minutes(2);
        while (count) {
            require(!stop && Clock::now() < deadline, "Window request cancelled or timed out. Check the window before retrying.");
            pollfd item{fd, short(writing ? POLLOUT : POLLIN), 0};
            int    rc = poll(&item, 1, 100);
            if (rc < 0 && errno == EINTR)
                continue;
            require(rc >= 0, "Window connection failed.");
            if (!rc)
                continue;
            auto n = writing ? send(fd, bytes, count, MSG_NOSIGNAL | MSG_DONTWAIT) : recv(fd, bytes, count, MSG_DONTWAIT);
            if (n < 0 && (errno == EINTR || errno == EAGAIN))
                continue;
            require(n > 0, "Window declined or disconnected. Inspect the window before retrying.");
            bytes += n;
            count -= n;
        }
    }
    Json remote(const std::string& message, const std::atomic_bool& stop)
    {
        require(message.size() <= request_limit, "Request too large.");
        auto size = htonl(message.size());
        transfer(reinterpret_cast<char*>(&size), 4, true, stop);
        auto bytes = message;
        transfer(bytes.data(), bytes.size(), true, stop);
        transfer(reinterpret_cast<char*>(&size), 4, false, stop);
        size = ntohl(size);
        require(size > 0 && size <= response_limit, "Invalid response length.");
        bytes.resize(size);
        transfer(bytes.data(), size, false, stop);
        auto reply = Json::parse(bytes, [](int depth, auto, auto&) {
            require(depth <= 32, "Too deeply nested window response.");
            return true;
        });
        require(reply.is_object(), "Invalid window response.");
        return reply;
    }
};
} // namespace

struct Connection::State
{
    std::shared_ptr<const Exchange>                   files;
    std::once_flag                                    load_profiles;
    std::shared_ptr<Profiles>                         profiles;
    std::mutex                                        mutex;
    std::map<std::string, std::shared_ptr<Workspace>> workspaces;

    void release(const std::string& id)
    {
        // Release the socket or join a cancelled job outside the registry lock.
        std::shared_ptr<Workspace> old;
        std::lock_guard            lock(mutex);
        auto                       it = workspaces.find(id);
        if (it != workspaces.end()) {
            old = std::move(it->second);
            workspaces.erase(it);
        }
    }

    Json create(const Json& args, const std::atomic_bool& stop)
    {
        auto id = workspace_id();
        {
            std::lock_guard lock(mutex);
            require(workspaces.size() < 8, "Workspace limit reached. Close an unused workspace first.");
            require(workspaces.emplace(id, nullptr).second, "Cannot reserve workspace.");
        }
        try {
            auto workspace = std::make_shared<Workspace>();
            Json handshake = {{"version", bridge_version}, {"name", "capabilities"}, {"arguments", {{"workspace_id", id}}}};
            Json data;
            if (args.contains("instance_id")) {
                workspace->attach(args.at("instance_id"));
                data = workspace->remote(handshake.dump(), stop);
                require(data.value("live", false) && data.contains("document_id") && data.contains("generation"),
                        data.value("error", "Expected an approved window."));
            } else {
                std::call_once(load_profiles, [&] { profiles = std::make_shared<Profiles>(Anycubic::profiles()); });
                workspace->history.open(args.contains("machine") ? profiles->defaults(args.at("machine")) : profiles->defaults());
                workspace->session.profiles = profiles;
                workspace->session.files    = files;
                data                        = workspace->session.execute(handshake, workspace->history, workspace->results, stop);
            }
            require(!stop, "Cancelled");
            Json result = {{"workspace_id", id}};
            for (auto key : {"live", "write", "files", "printer_review", "engine_installed", "document_id", "generation"})
                result[key] = data.at(key);
            result["unattended_print"] = data.value("unattended_print", false);
            std::lock_guard lock(mutex);
            workspaces.at(id) = std::move(workspace);
            return result;
        } catch (...) {
            release(id);
            throw;
        }
    }

    Json invoke(const std::string& message, const std::atomic_bool& stop)
    {
        require(!stop, "Cancelled");
        auto  call = request(message);
        auto& a    = call.at("arguments");
        auto  name = call.at("name").get<std::string>();
        if (name == "instances_list") {
            Json out = {{"instances", Json::array()}};
            if (runtime_directory())
                for (auto& file : fs::directory_iterator(runtime())) {
                    auto id = file.path().filename().string();
                    if (g_uuid_string_is_valid(id.c_str()) && fs::is_socket(file.symlink_status()) && live_window(file.path()))
                        out["instances"].push_back(id);
                }
            return out;
        }
        if (name == "workspace_create" || name == "instance_attach")
            return create(a, stop);
        if (name == "capabilities" && !a.contains("workspace_id"))
            return capabilities(a);

        auto                       id = a.at("workspace_id").get<std::string>();
        std::shared_ptr<Workspace> w;
        {
            std::lock_guard lock(mutex);
            auto            it = workspaces.find(id);
            require(it != workspaces.end() && it->second, "Unknown or closed workspace. Create or attach explicitly.");
            w = it->second;
        }
        if (name == "workspace_close") {
            if (w->fd < 0) {
                require(!w->history.dirty() || a.value("discard", false), "Save the private project or explicitly discard changes.");
                if (a.value("discard", false) || a.contains("document_id") || a.contains("expected_generation"))
                    require(a.value("document_id", "") == w->history.document_id() && a.contains("expected_generation") &&
                                a.at("expected_generation") == w->history.generation(),
                            "Inspect the current revision before closing.");
            } else {
                require(a.size() == 1, "Closing a shared workspace only disconnects the window. Supply just workspace_id.");
            }
            require(!stop, "Cancelled");
            release(id);
            return {{"workspace_id", id}, {"closed", true}};
        }
        Json data;
        if (w->fd >= 0) {
            try {
                data = w->remote(message, stop);
            } catch (...) {
                // A failed stream may contain a partial frame. Revoke this ID.
                release(id);
                throw;
            }
        } else
            data = w->session.execute(call, w->history, w->results, stop);
        data["workspace_id"] = id;
        return data;
    }
};
Connection::Connection(const std::string& root) : state(std::make_unique<State>())
{
    if (!root.empty())
        state->files = std::make_shared<Exchange>(root);
}
Connection::~Connection() = default;
void        Connection::abandon(const std::string& id) { state->release(id); }
std::string Connection::invoke(const std::string& message, const std::atomic_bool& stop)
{
    try {
        auto response = state->invoke(message, stop).dump(-1, ' ', false, Json::error_handler_t::replace);
        require(response.size() <= response_limit, "Result too large. Request fewer items.");
        return response;
    } catch (const std::exception& e) {
        return Json{{"error", e.what()}}.dump(-1, ' ', false, Json::error_handler_t::replace);
    }
}
} // namespace SlicerKlein::App::Automation
