// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-FileCopyrightText: 2026 Nino Bondonno
// SPDX-License-Identifier: GPL-3.0-or-later AND MIT
#pragma once

#include "PrinterService.hpp"
#include <nlohmann/json.hpp>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace SlicerKlein::App::Lan {
using Json = nlohmann::json;

void        require(bool ok, Error reason = Error::Unavailable);
std::string checksum(std::string_view bytes, bool md5 = false);
std::string random_id(size_t length);
std::string field(const Json& object, const char* key);
const Json& member(const Json& object, const char* key);
Json        parse(std::string_view bytes);
bool        private_ip(const std::string& host);
bool        candidate(const std::string& host, unsigned port, std::string packet);
bool        camera_url(const std::string& host, const std::string& url);

struct Connection
{
    std::string host, model, model_id, identity, device, username, password;
};

class State
{
public:
    explicit State(const Connection& connection, const std::string& certificate);
    void        apply(const std::string& topic, const Json& packet);
    Report      report() const;
    Report      validate(const Device& device) const;
    Json        mapping(const PrintRequest& request) const;
    bool        started(const std::string& filename) const;
    bool        can_control(const Control& request) const;
    std::string task_id() const { return field(job, "task"); }
    std::string camera() const;
    // A capture URL may contain a short-lived token. It stays inside the transport.
    std::string capture_url;
    unsigned    capture_count = 0, light_count = 0, light_refusals = 0, peripheral_count = 0;
    bool        capture_failed = false;
    unsigned    info_count = 0, project_count = 0, boxes_count = 0, holder_count = 0;
    int         refusal = 0;

private:
    void                                 temperatures(const Json& data);
    void                                 project(const Json& data, const std::string& state, bool authoritative);
    void                                 boxes(const Json& data, bool full);
    bool                                 active() const;
    std::string                          address, model_id, model, reported_model, fingerprint;
    std::string                          name, firmware, status, stream;
    std::optional<bool>                  has_camera, camera_light;
    Json                                 job, holder;
    Json                                 metrics = Json::object();
    std::map<std::pair<int, int>, Spool> slots;
    std::map<std::string, int>           errors;
};

constexpr size_t max_job = 512u * 1024 * 1024;
void             validate_slice(const PrintRequest& request);
} // namespace SlicerKlein::App::Lan
