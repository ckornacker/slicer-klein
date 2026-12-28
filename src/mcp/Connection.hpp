// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <atomic>
#include <memory>
#include <string>

namespace SlicerKlein::App::Automation {
constexpr int    bridge_version    = 2;
constexpr size_t workspace_id_size = 36;
constexpr size_t request_limit = 1024 * 1024, response_limit = 16 * 1024 * 1024;
std::string      definitions();
std::string      catalog_version();
std::string      runtime();
int              peer_pid(int socket);
class Connection
{
    struct State;
    std::unique_ptr<State> state;

public:
    explicit Connection(const std::string& root);
    ~Connection();
    // Serialize calls for the same workspace. Different IDs may run concurrently.
    std::string invoke(const std::string& message, const std::atomic_bool& stop);
    // Drop a newly allocated workspace if cancellation prevents delivery of its ID.
    void abandon(const std::string& id);
};
} // namespace SlicerKlein::App::Automation
