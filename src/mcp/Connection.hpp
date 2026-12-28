#pragma once
#include <memory>
#include <string>

namespace SlicerKlein::App::Automation {
constexpr size_t request_limit = 1024 * 1024, response_limit = 16 * 1024 * 1024;
std::string      definitions();
std::string      runtime();
int              peer_pid(int socket);
class Connection
{
    struct State;
    std::unique_ptr<State> state;

public:
    explicit Connection(const std::string& root);
    ~Connection();
    std::string invoke(const std::string& message);
    void        reset_cancel();
    void        cancel();
};
} // namespace SlicerKlein::App::Automation
