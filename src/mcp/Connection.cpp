#include "Connection.hpp"
#include "Automation.hpp"
#include "application/Anycubic.hpp"
#include <arpa/inet.h>
#include <glib.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace SlicerKlein::App::Automation {
std::string definitions() { return catalog().dump(); }
std::string runtime()
{
    auto path = g_getenv("XDG_RUNTIME_DIR");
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
    ucred     credentials{};
    socklen_t n = sizeof credentials;
    return getsockopt(socket, SOL_SOCKET, SO_PEERCRED, &credentials, &n) == 0 && credentials.uid == getuid() ? credentials.pid : -1;
}
struct Connection::State
{
    History history;
    Results results;
    Session session;
    int     fd       = -1;
    bool    detached = false;
    ~State() { disconnect(); }
    void disconnect()
    {
        if (fd >= 0)
            close(fd);
        fd = -1;
    }
    void transfer(char* bytes, size_t count, bool writing)
    {
        auto deadline = Clock::now() + std::chrono::minutes(2);
        while (count) {
            require(!session.stop && Clock::now() < deadline, "Window request cancelled or timed out. Check the window before retrying.");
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
    std::string remote(const std::string& message)
    {
        try {
            require(message.size() <= request_limit, "Request too large.");
            auto size = htonl(message.size());
            transfer(reinterpret_cast<char*>(&size), 4, true);
            auto bytes = message;
            transfer(bytes.data(), bytes.size(), true);
            transfer(reinterpret_cast<char*>(&size), 4, false);
            size = ntohl(size);
            require(size > 0 && size <= response_limit, "Invalid response length.");
            bytes.resize(size);
            transfer(bytes.data(), size, false);
            return bytes;
        } catch (...) {
            disconnect();
            detached = true;
            throw;
        }
    }
    std::string invoke(const std::string& message)
    {
        require(!session.stop, "Cancelled");
        auto  call = request(message);
        auto& a    = call.at("arguments");
        auto  name = call.at("name").get<std::string>();
        if (name == "instances_list") {
            Json out = {{"instances", Json::array()}};
            if (g_getenv("XDG_RUNTIME_DIR"))
                for (auto& file : fs::directory_iterator(runtime())) {
                    auto id = file.path().filename().string();
                    if (g_uuid_string_is_valid(id.c_str()) && fs::is_socket(file.symlink_status()))
                        out["instances"].push_back(id);
                }
            return out.dump();
        }
        if (name == "instance_attach") {
            disconnect();
            detached = a.contains("instance_id");
            if (detached) {
                auto id = a.at("instance_id").get<std::string>();
                require(g_uuid_string_is_valid(id.c_str()), "Choose a shared instance ID.");
                auto        path = runtime() + "/" + id;
                sockaddr_un address{};
                address.sun_family = AF_UNIX;
                require(path.size() < sizeof address.sun_path, "Runtime path too long.");
                memcpy(address.sun_path, path.c_str(), path.size() + 1);
                fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
                if (fd < 0 || connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof address) || peer_pid(fd) <= 0) {
                    disconnect();
                    throw Error("Shared window unavailable.");
                }
                return remote(Json{{"version", 1}, {"name", "capabilities"}, {"arguments", Json::object()}}.dump());
            }
            return Json{{"live", false}, {"detached", true}}.dump();
        }
        if (fd >= 0)
            return remote(message);
        require(!detached,
                "Window disconnected. Reattach explicitly or call instance_attach with no arguments to use the private project.");
        if (!session.profiles) {
            auto profiles = std::make_shared<Profiles>(Anycubic::profiles());
            history.open(profiles->defaults());
            session.profiles = profiles;
        }
        return session.execute(call, history, results).dump(-1, ' ', false, Json::error_handler_t::replace);
    }
};
Connection::Connection(const std::string& root) : state(std::make_unique<State>())
{
    if (!root.empty()) {
        state->session.grant_files(root);
    }
}
Connection::~Connection() = default;
void        Connection::cancel() { state->session.stop = true; }
void        Connection::reset_cancel() { state->session.stop = false; }
std::string Connection::invoke(const std::string& message)
{
    try {
        auto response = state->invoke(message);
        require(response.size() <= response_limit, "Result too large. Request fewer items.");
        return response;
    } catch (const std::exception& e) {
        return Json{{"error", e.what()}}.dump(-1, ' ', false, Json::error_handler_t::replace);
    }
}
} // namespace SlicerKlein::App::Automation
