// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "application/Controller.hpp"
#include "application/Design.hpp"
#include <chrono>
#include <future>
#include <nlohmann/json.hpp>

namespace SlicerKlein::App::Automation {
using Json                             = nlohmann::json;
using Clock                            = std::chrono::steady_clock;
using Error                            = std::runtime_error;
inline constexpr int max_input_mib     = 512;
inline const Json    export_extensions = {{"stl", ".stl"},     {"generic", ".3mf"}, {"vendor", ".3mf"}, {"setup", ".json"},
                                          {"gcode", ".gcode"}, {"package", ".3mf"}, {"paths", ".obj"}};
inline void          require(bool ok, const std::string& message)
{
    if (!ok)
        throw Error(message);
}
inline Json xyz(const Vec& v) { return {v.x(), v.y(), v.z()}; }
inline Vec  vector3(const Json& a) { return Vec(a.at(0).get<float>(), a.at(1).get<float>(), a.at(2).get<float>()); }
inline const std::vector<std::string> shapes   = {"box",  "round_box", "cylinder", "hexagon", "slot",
                                                  "cone", "tube",      "tray",     "key_tag", "sphere"};
inline const std::vector<std::string> sides    = {"top", "front", "right", "back", "left", "bottom"};
inline const std::vector<std::string> styles   = {"bold", "regular", "serif", "mono"};
inline const std::vector<std::string> roles    = {"solid", "negative", "modifier", "enforce", "block"};
inline const std::vector<std::string> features = {"wall", "infill", "support", "surface", "other"};
inline const std::vector<std::string> schemes  = {"feature", "slot", "speed", "flow", "width", "height", "seconds", "temperature", "fan"};
inline const std::vector<std::string> markers  = {"travel", "retract", "prime", "wipe", "seam"};
inline const std::vector<std::string> brushes  = {"triangle", "brush", "coplanar", "band", "connected", "gaps"};
inline const std::vector<std::string> calibration =
    {"outer_wall_speed", "filament_flow_ratio",     "pressure_advance",   "filament_retraction_length", "filament_max_volumetric_speed",
     "outer_wall_jerk",  "outer_wall_acceleration", "nozzle_temperature", "nozzle_temperature_BRASS",   "nozzle_temperature_HS"};
inline size_t index_of(const std::vector<std::string>& choices, const std::string& key)
{
    auto it = std::find(choices.begin(), choices.end(), key);
    require(it != choices.end(), "Unknown choice: " + key);
    return it - choices.begin();
}
const Json& catalog();
const Json& commands();
void        validate(const Json& schema, const Json& value, const std::string& field);
Json        request(const std::string& message);
Json        capabilities(const Json& args);
size_t      find_plate(const Project& project, const std::string& id);
size_t      find_part(const Plate& plate, const std::string& id);

// Expose a single directory of named files. Stage input/output under private names.
class File
{
    fs::path directory;

public:
    fs::path path;
    File(const fs::path& root, const std::string& name, bool reading);
    File(const File&) = delete;
    ~File();
    void publish(const fs::path& root, bool overwrite);
};
struct Draft
{
    Project                            project;
    std::string                        id = session_id();
    size_t                             generation;
    Clock::time_point                  created = Clock::now();
    std::vector<std::string>           warnings;
    std::map<std::string, std::string> aliases;
    void apply(const Json& operations, const Profiles& profiles, const fs::path& root, const std::atomic_bool& stop);
};
struct Frame
{
    std::string     id, draft;
    size_t          generation = 0, plate = 0;
    int             only = -1, width = 0, height = 0;
    Eigen::Vector3d center, right, up, normal;
    double          scale = 0, distance = 0;
    Json            render(const Json& args, const Project& p, const Vec& bed, const Result* result, const std::atomic_bool& stop);
    Json            pick(const Json& args, const Project& p) const;
};
struct Job
{
    std::string                   id = session_id(), state = "running", error;
    std::atomic_bool              cancel{false};
    std::atomic_int               percent{0};
    std::unique_ptr<SlicePlan>    plan;
    std::future<Results>          future;
    std::map<size_t, std::string> outputs;
    ~Job()
    {
        cancel = true;
        if (future.valid())
            future.wait();
    }
};
// All private workspaces share a pinned directory. GTK grants are separate.
struct Exchange
{
    explicit Exchange(const fs::path& directory);
    Exchange(const Exchange&)            = delete;
    Exchange& operator=(const Exchange&) = delete;
    ~Exchange();
    fs::path root;

private:
    int directory_fd;
};
struct Session
{
    std::shared_ptr<Profiles>                            profiles;
    std::shared_ptr<const Exchange>                      files;
    bool                                                 live = false, writable = true, printers = false;
    std::unique_ptr<Draft>                               draft;
    Frame                                                frame;
    std::unique_ptr<Job>                                 job;
    std::shared_ptr<Result>                              external;
    std::map<std::string, std::weak_ptr<Result>>         ids;
    std::map<std::string, std::pair<Json, Json>>         receipts;
    std::function<Json(const std::string&, const Json&)> desktop;
    std::string                                          identify(const std::shared_ptr<Result>& result);
    std::shared_ptr<Result>                              lookup(const std::string& id, const Results& results);
    Json execute(const Json& call, History& history, Results& results, const std::atomic_bool& stop);
    Json run(const Json& call, History& history, Results& results, const std::atomic_bool& stop);
};
} // namespace SlicerKlein::App::Automation
