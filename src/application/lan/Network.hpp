#pragma once

#include "Protocol.hpp"
#include <mosquitto.h>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>

namespace SlicerKlein::App::Lan {
using Clock = std::chrono::steady_clock;
std::vector<std::string> discover(GCancellable* stop);
// Test drivers inject an address source here. The production factory always
// validates private IPv4 addresses and never accepts a runtime override.
using Candidates = std::vector<std::string> (*)(const std::optional<std::string>&, GCancellable*);
std::unique_ptr<PrinterService> make_service(Candidates candidates);
std::string                     local_ip(const std::string& host);
void                            check_cancelled(GCancellable* stop);

// Only the MQTT callbacks touch the inbox from outside the service worker.
// Printer state and the protocol parser stay confined to the worker.
class Session
{
public:
    Session(const std::string& address, GCancellable* stop);
    ~Session();
    void         poll(int milliseconds = 50);
    void         refresh(GCancellable* stop, const PrintRequest* print = nullptr);
    void         query(const std::string& kind);
    void         command(const std::string& kind, const std::string& action, const Json& data);
    const State& state() const { return *reports; }

private:
    struct Inbox
    {
        std::mutex                                      mutex;
        std::condition_variable                         changed;
        std::deque<std::pair<std::string, std::string>> packets;
        std::string                                     pin;
        bool                                            failed = false;
    } inbox;
    struct ClientDeleter
    {
        // Duplicate before the network thread starts so the descriptor can
        // never be recycled under a cancellation/shutdown request.
        int  handshake_socket = -1;
        void operator()(mosquitto* client) const;
    };
    void                   publish(const std::string& kind, const Json& packet);
    void                   receive(const mosquitto_message& message);
    std::unique_ptr<State> reports;
    std::string            incoming, outgoing;
    // Stop and join callbacks before destroying anything they access, even if construction fails.
    std::unique_ptr<mosquitto, ClientDeleter> client{nullptr, ClientDeleter{}};
};

Report start(Session& session, const PrintRequest& request, GCancellable* stop, const Progress& progress);
Report control(Session& session, const Control& request, GCancellable* stop);

// Hand off decoded video to a viewer on its owning context. The viewer
// owns the callback and can detach it synchronously by releasing it.
Frame camera_delivery(GMainContext* owner, std::weak_ptr<Frame> viewer);

class Camera
{
public:
    virtual ~Camera()                                         = default;
    virtual std::optional<CameraError> poll(Session& session) = 0;
    virtual void                       stop(Session& session) = 0;
};
std::unique_ptr<Camera> open_camera(Session& session, Frame frame);
} // namespace SlicerKlein::App::Lan
