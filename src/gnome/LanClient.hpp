#pragma once
#include <adwaita.h>
#include <functional>
#include <string>
#include <string_view>
#include <nlohmann/json.hpp>

namespace Slic3r::Gnome::Lan {
using Json = nlohmann::json;
Json request(const Json& command, std::string_view gcode = {}, std::function<void(int)> progress = {});
using CameraSwitch = std::function<bool(bool)>;
CameraSwitch monitor(AdwDialog* owner, const Json& command, std::function<void(const Json&)> update, std::function<void()> disconnected);
void         stop_monitor(AdwDialog* owner);
} // namespace Slic3r::Gnome::Lan
