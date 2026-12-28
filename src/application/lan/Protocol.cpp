// Wire fields and report semantics follow anycubic-lan 0.1.3.
#include "Protocol.hpp"
#include "Models.hpp"
#include <gio/gio.h>
#include <openssl/rand.h>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <set>
#include <sstream>

namespace SlicerKlein::App::Lan {
void require(bool ok, Error reason)
{
    if (!ok)
        throw Problem{reason};
}

std::string checksum(std::string_view bytes, bool md5)
{
    // Firmware requires MD5 for file integrity and the signed /ctrl query.
    g_autofree char* text = g_compute_checksum_for_data(md5 ? G_CHECKSUM_MD5 : G_CHECKSUM_SHA256,
                                                        reinterpret_cast<const guchar*>(bytes.data()), bytes.size());
    require(text);
    return text;
}

std::string random_id(size_t length)
{
    static constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    std::string           id;
    while (id.size() < length) {
        unsigned char bytes[32];
        require(RAND_bytes(bytes, sizeof bytes) == 1);
        for (auto byte : bytes)
            if (byte < 252 && id.size() < length)
                id += alphabet[byte % 36];
    }
    return id;
}

const Json& member(const Json& object, const char* key)
{
    static const Json missing;
    auto              it = object.find(key);
    return it == object.end() ? missing : *it;
}

std::string field(const Json& object, const char* key)
{
    const auto& value = member(object, key);
    return value.is_string() ? value.get<std::string>() : "";
}

Json parse(std::string_view bytes)
{
    return Json::parse(
        bytes.begin(), bytes.end(),
        [](int depth, Json::parse_event_t, Json&) {
            require(depth <= 32);
            return true;
        },
        false);
}

bool private_ip(const std::string& host)
{
    if (host.find('\0') != std::string::npos)
        return false;
    g_autoptr(GInetAddress) ip = g_inet_address_new_from_string(host.c_str());
    return ip && g_inet_address_get_family(ip) == G_SOCKET_FAMILY_IPV4 && g_inet_address_get_is_site_local(ip);
}

std::vector<std::string> addresses(std::string input)
{
    std::replace(input.begin(), input.end(), ',', ' ');
    std::istringstream       words(input);
    std::vector<std::string> result;
    for (std::string s; words >> s;) {
        require(private_ip(s));
        if (std::find(result.begin(), result.end(), s) == result.end())
            result.push_back(s);
        require(result.size() <= 16, Error::TooManyHosts);
    }
    require(!result.empty());
    return result;
}

bool candidate(const std::string& host, unsigned port, std::string packet)
{
    for (auto& c : packet)
        c = g_ascii_tolower(c);
    return port == 1900 && private_ip(host) &&
           (packet.empty() || packet.find("ac:3dprinter") != std::string::npos || packet.find(":18910/") != std::string::npos);
}

bool camera_url(const std::string& host, const std::string& url)
{
    return url.size() <= 4096 && url.find_first_of("\r\n#") == std::string::npos && url.find('\0') == std::string::npos &&
           url.rfind("http://" + host + ":18088/", 0) == 0;
}

namespace {
bool one_of(const std::string& value, std::initializer_list<const char*> names)
{
    return std::find(names.begin(), names.end(), value) != names.end();
}

std::string label(const std::string& text)
{
    std::string result;
    bool        space = false;
    int         count = 0;
    for (auto p = text.data(); p < text.data() + text.size() && count < 100;) {
        auto c    = g_utf8_get_char(p);
        auto next = g_utf8_next_char(p);
        if (g_unichar_isspace(c))
            space = !result.empty();
        else if (!g_unichar_iscntrl(c)) {
            if (space)
                result += " ";
            space = false;
            result.append(p, next - p);
            ++count;
        }
        p = next;
    }
    return result;
}

std::string normalized_model(std::string name)
{
    name.erase(std::remove_if(name.begin(), name.end(), [](char c) { return g_ascii_isspace(c); }), name.end());
    for (auto& c : name)
        c = g_ascii_tolower(c);
    if (name.rfind("anycubic", 0) == 0)
        name.erase(0, 8);
    return name;
}

bool matches_model(const std::string& reported, const std::string& expected)
{
    if (reported.empty())
        return true;
    auto name = normalized_model(reported);
    return name == expected || name == expected + "combo";
}

std::string upper(std::string s)
{
    for (auto& c : s)
        c = g_ascii_toupper(c);
    return s;
}

int integer(const Json& object, const char* key, int fallback = -1)
{
    auto& x = member(object, key);
    return x.is_number_integer() && x >= -1000000000 && x <= 1000000000 ? x.get<int>() : fallback;
}

std::string task_number(const Json& data)
{
    for (auto key : {"task_id", "taskid"}) {
        auto& value = member(data, key);
        if (!value.is_string() && !value.is_number_integer())
            continue;
        auto    s      = value.is_string() ? value.get<std::string>() : value.dump();
        int64_t number = 0;
        auto    r      = std::from_chars(s.data(), s.data() + s.size(), number);
        if (r.ec == std::errc{} && r.ptr == s.data() + s.size())
            return std::to_string(number);
    }
    return {};
}

std::string color(const Json& rgb)
{
    if (!rgb.is_array() || rgb.size() != 3)
        return {};
    std::string    result   = "#";
    constexpr char digits[] = "0123456789ABCDEF";
    for (auto& c : rgb) {
        if (!c.is_number_integer() || c < 0 || c > 255)
            return {};
        result += digits[c.get<int>() >> 4];
        result += digits[c.get<int>() & 15];
    }
    return result;
}

void metric(Json& dest, const char* key, const Json& value)
{
    if (value.is_number() && std::abs(value.get<double>()) < 1e9)
        dest[key] = value;
}
} // namespace

State::State(const Connection& connection, const std::string& certificate)
    : address(connection.host)
    , model_id(connection.model_id)
    , model(connection.model)
    , fingerprint(checksum(Json::array({model_id, connection.identity, certificate}).dump()))
{}

void State::temperatures(const Json& data)
{
    metric(metrics, "bed", member(data, "curr_hotbed_temp"));
    metric(metrics, "nozzle", member(data, "curr_nozzle_temp"));
}

bool State::active() const
{
    auto code = integer(job, "print_status");
    return job.is_object() && code != 2 && code != 3 &&
           !one_of(field(job, "state"), {"finished", "stopped", "stoped", "failed", "canceled", "cancelled"});
}

void State::project(const Json& data, const std::string& state, bool authoritative)
{
    if (authoritative && data.is_null()) {
        job = nullptr;
        return;
    }
    if (!data.is_object())
        return;
    auto id       = task_number(data);
    auto filename = field(data, "filename");
    auto local    = field(data, "localtask");
    if (!authoritative && id.empty() && (state != "updated" || !active()))
        return;
    // Kobra 4 reuses -1. Never carry the previous job's state across a file change.
    if (!job.is_object() || (!id.empty() && !task_id().empty() && id != task_id()) ||
        (!filename.empty() && !field(job, "filename").empty() && filename != field(job, "filename")) ||
        (!local.empty() && !field(job, "localtask").empty() && local != field(job, "localtask")))
        job = Json::object();
    if (!id.empty())
        job["task"] = id;
    if (!filename.empty())
        job["filename"] = filename;
    if (!local.empty())
        job["localtask"] = local;
    auto word = field(data, "state");
    if (!state.empty() && !one_of(state, {"updated", "done", "success"}))
        word = state;
    if (!word.empty())
        job["state"] = word;
    auto code = integer(data, "print_status");
    if (code >= 1 && code <= 9 && code != 8)
        job["print_status"] = code;
    auto& paused = member(data, "pause");
    if (paused.is_boolean() || paused == 0 || paused == 1)
        job["pause"] = paused == true || paused == 1;
    metric(job, "progress", member(data, "progress"));
    metric(job, "minutes", member(data, "remain_time"));
    metric(job, "layer", member(data, "curr_layer"));
    metric(job, "total", member(data, "total_layers"));
}

void State::boxes(const Json& data, bool full)
{
    auto& list = data.contains("multi_color_box") ? data.at("multi_color_box") : data;
    if (full) {
        // Only a list (possibly empty) or a complete single box replaces
        // the inventory. Acknowledgements have no slot information.
        if (!list.is_array() && !(integer(list, "id") >= 0 && member(list, "slots").is_array()))
            return;
        ++boxes_count;
        slots.clear();
    }
    auto add = [&](const Json& box) {
        int   id    = integer(box, "id");
        auto& items = member(box, "slots");
        if (id < 0 || id >= 2 || !items.is_array())
            return;
        for (auto& item : items) {
            int index = integer(item, "index");
            if (index < 0 || index >= 4)
                continue;
            auto key = std::make_pair(id, index);
            if (integer(item, "edit_status") == 2) {
                slots.erase(key);
                continue;
            }
            auto& slot = slots.try_emplace(key, Spool{id, index, {}, {}}).first->second;
            if (item.contains("type"))
                slot.material = upper(label(field(item, "type")));
            if (item.contains("color"))
                slot.color = color(item.at("color"));
        }
    };
    if (list.is_array())
        for (auto& box : list)
            add(box);
    else
        add(list);
}

void State::apply(const std::string& topic, const Json& packet)
{
    if (!packet.is_object() || packet.empty() || (packet.size() == 1 && packet.contains("msgid")))
        return;
    auto kind = packet.contains("type") ? field(packet, "type") : topic;
    if (!one_of(kind, {"info", "tempature", "multiColorBox", "peripherie", "extfilbox", "print", "video", "light"}))
        return;
    auto  state = field(packet, "state"), action = field(packet, "action");
    auto& data = member(packet, "data");
    int   code = integer(packet, "code", 0);
    // Optional peripheral errors must not poison print authorization.
    if (kind == "video" || kind == "light") {
        const bool failed = state == "failed" || (code != 0 && code != 200);
        if (!failed && !state.empty() && !one_of(state, {"done", "success", "updated"}))
            return;
        if (kind == "video") {
            if (action == "startCapture") {
                ++capture_count;
                capture_failed = failed;
                capture_url    = field(member(data, "urls"), "rtspUrl");
                if (!capture_url.empty() && !camera_url(address, capture_url)) {
                    capture_url.clear();
                    capture_failed = true;
                }
            }
            return;
        }
        if (failed) {
            if (action == "control")
                ++light_refusals;
            return;
        }
        // Kobra 4 reports the camera LED as type 3. Type 2 is a different lamp.
        const auto& lights = member(data, "lights");
        const Json* lamp   = &data;
        if (lights.is_array()) {
            auto it = std::find_if(lights.begin(), lights.end(), [](const Json& entry) { return integer(entry, "type") == 3; });
            lamp    = it == lights.end() ? nullptr : &*it;
        } else if (integer(data, "type") != 3)
            return;
        ++light_count;
        camera_light.reset();
        if (lamp) {
            const auto& status = member(*lamp, "status");
            if (status.is_boolean() || integer(*lamp, "status") == 0 || integer(*lamp, "status") == 1)
                camera_light = status == true || status == 1;
        }
        return;
    }
    if (kind == "multiColorBox" && (code == 0 || code == 200) && !one_of(state, {"done", "success"}))
        code = integer(data, "code", code);
    if (state == "failed" || (code != 0 && code != 200)) {
        errors[kind] = (code == 0 || code == 200) ? -1 : code;
        if (kind == "print")
            refusal = errors[kind];
        return;
    }
    if (member(packet, "code").is_number_integer()) {
        errors.erase(kind);
        if (kind == "print")
            refusal = 0;
    }
    if (kind == "info" && data.is_object()) {
        if (!field(data, "state").empty()) {
            status = field(data, "state");
            ++info_count;
        }
        if (data.contains("printerName"))
            name = label(field(data, "printerName"));
        if (data.contains("version"))
            firmware = label(field(data, "version"));
        if (!field(data, "model").empty())
            reported_model = field(data, "model");
        if (data.contains("urls"))
            stream = field(data.at("urls"), "rtspUrl");
        temperatures(member(data, "temp"));
        if (data.contains("project")) {
            auto& current = data.at("project");
            if (!current.is_object() && !current.is_null()) {
                status = "unknown";
                job    = nullptr;
                return;
            }
            if (!field(data, "state").empty()) {
                ++project_count;
                // A new authoritative report must establish the job identity on its own.
                job = nullptr;
            }
            project(current, "", true);
        }
        if (data.contains("last_project"))
            previous = data.at("last_project");
    } else if (kind == "tempature")
        temperatures(data);
    else if (kind == "peripherie" && data.contains("camera")) {
        const auto& camera = data.at("camera");
        if (camera.is_boolean() || integer(data, "camera") == 0 || integer(data, "camera") == 1) {
            has_camera = camera == 1 || camera == true;
            if (!*has_camera)
                camera_light.reset();
            ++peripheral_count;
        }
    } else if (kind == "multiColorBox") {
        if (action != "getInfo" || state.empty() || one_of(state, {"done", "success"}))
            boxes(data, action == "getInfo");
    } else if (kind == "extfilbox" && action != "auto" && (state.empty() || one_of(state, {"done", "success"}))) {
        // An empty acknowledgement must never clear a known empty holder.
        // Require a new reading for each sensor field previously reported.
        if (!data.contains("loaded") && !data.contains("type"))
            return;
        bool complete = true;
        for (auto key : {"loaded", "type"}) {
            if (data.contains(key))
                holder[key] = data.at(key);
            else if (holder.contains(key))
                complete = false;
        }
        if (complete)
            ++holder_count;
    } else if (kind == "print" &&
               !one_of(state, {"extfilbox_filament_feeding", "ace_filament_feeding", "extfilbox_filament_unfeeding", "nozzle_purging"}))
        project(data, state, false);
}

std::string State::camera() const { return has_camera.value_or(true) && camera_url(address, stream) ? stream : ""; }

Report State::report() const
{
    Report r;
    r.device      = {address, fingerprint};
    r.status      = status == "free" ? Status::Idle : status == "busy" ? Status::Busy : Status::Unknown;
    auto filename = field(job, "filename");
    if (active()) {
        auto state  = field(job, "state");
        bool paused = one_of(state, {"pausing", "paused"}) || (member(job, "pause") == true && !one_of(state, {"resumed", "resuming"}));
        r.status    = state == "stopping" ? Status::Busy : paused ? Status::Paused : Status::Printing;
        if (!filename.empty() && !task_id().empty())
            r.task = checksum(Json::array({task_id(), filename, field(job, "localtask")}).dump());
    }
    auto value = [](const Json& data, const char* key) -> std::optional<double> {
        auto& m = member(data, key);
        if (m.is_number())
            return m.get<double>();
        return {};
    };
    r.nozzle   = value(metrics, "nozzle");
    r.bed      = value(metrics, "bed");
    r.progress = value(job, "progress");
    r.minutes  = value(job, "minutes");
    r.layer    = value(job, "layer");
    r.total    = value(job, "total");
    if (!errors.empty())
        r.error = errors.begin()->second;
    for (auto& entry : slots)
        r.slots.push_back(entry.second);
    // Both names are optional, but neither may contradict the hardware ID.
    for (auto& entry : models) {
        if (entry.id != model_id)
            continue;
        auto expected = normalized_model(std::string(entry.name));
        if (matches_model(model, expected) && matches_model(reported_model, expected)) {
            r.supported = true;
            r.model     = entry.name;
        }
        break;
    }
    if (!r.supported) {
        r.model = label(model.empty() ? reported_model : model);
        if (r.model.empty())
            r.model = "Anycubic " + model_id;
    }
    r.name     = name;
    r.firmware = firmware;
    r.job      = label(filename);
    if (has_camera == false)
        r.camera = CameraAvailability::Missing;
    else if (has_camera == true || !camera().empty())
        r.camera = CameraAvailability::Present;
    if (r.matches("Anycubic Kobra 4") && r.camera == CameraAvailability::Present)
        r.camera_light = camera_light;
    r.previous       = label(field(previous, "filename"));
    r.previous_state = label(field(previous, "state"));
    return r;
}

Report State::validate(const Device& device) const
{
    auto current = report();
    require(current.supported && device.fingerprint == fingerprint && device.address == address, Error::Changed);
    return current;
}

bool State::started(const std::string& filename) const
{
    auto name = field(job, "filename");
    auto code = integer(job, "print_status");
    return active() && name.substr(name.find_last_of("/\\") + 1) == filename &&
           (one_of(field(job, "state"), {"preheating", "auto_leveling", "printing"}) || code == 1 || code == 6 || code == 9);
}

bool State::can_control(const Control& request) const
{
    auto current = validate(request.device);
    if (current.task.empty() || request.task != current.task)
        return false;
    return (current.status == Status::Printing && (request.action == Action::Pause || request.action == Action::Stop)) ||
           (current.status == Status::Paused && (request.action == Action::Resume || request.action == Action::Stop));
}

Json State::mapping(const PrintRequest& request) const
{
    auto current = validate(request.device);
    require(current.matches(request.profile.model), Error::Changed);
    require(current.status == Status::Idle && errors.empty(), Error::Busy);
    const auto& paints  = request.paints;
    const auto& targets = request.targets;
    require(!paints.empty() && targets.size() == paints.size(), Error::Filament);
    Json entries = Json::array();
    if (targets.size() == 1 && !targets.front()) {
        auto        material = upper(label(field(holder, "type")));
        const auto& loaded   = member(holder, "loaded");
        require((!holder.contains("loaded") || loaded == 1 || loaded == true) &&
                    (!holder.contains("type") || member(holder, "type").is_string()) &&
                    (material.empty() || material == upper(paints[0].material)),
                Error::Filament);
        return {{"use_ams", false}, {"ams_box_mapping", entries}};
    }
    auto rgb = [](const std::string& text) {
        Json bytes = Json::array();
        for (size_t p : {1, 3, 5})
            bytes.push_back(std::stoi(text.substr(p, 2), nullptr, 16));
        return bytes;
    };
    std::set<int> used;
    for (size_t i = 0; i < paints.size(); ++i) {
        require(targets[i].has_value(), Error::Filament);
        const auto& target = *targets[i];
        const auto& paint  = paints[i];
        auto        slot   = slots.find({0, target.index});
        require(slot != slots.end() && slot->second == target && used.insert(target.index).second && !target.color.empty() &&
                    target.material != "TPU" && target.material == upper(paint.material),
                Error::Filament);
        entries.push_back({{"paint_index", paint.index},
                           {"material_type", paint.material},
                           {"paint_color", rgb(paint.color)},
                           {"ams_index", target.index},
                           {"ams_color", rgb(target.color)}});
    }
    return {{"use_ams", true}, {"ams_box_mapping", entries}};
}

namespace {
std::string_view line(std::string_view block, const std::string& key)
{
    auto pos = block.find(key);
    require(pos != std::string_view::npos && (pos == 0 || block[pos - 1] == '\n'), Error::Slice);
    pos += key.size();
    return block.substr(pos, block.find_first_of("\r\n", pos) - pos);
}
} // namespace

std::vector<Paint> slice_paints(std::string_view bytes)
{
    auto header = bytes.substr(0, 128 * 1024);
    header      = header.substr(0, header.find("; HEADER_BLOCK_END"));
    auto paints = parse(line(header, "; paint_info = "));
    require(paints.is_array() && !paints.empty() && paints.size() <= 4, Error::Filament);
    std::set<int>      indices;
    std::vector<Paint> result;
    for (auto& paint : paints) {
        auto index    = integer(paint, "paint_index");
        auto rgb      = color(member(paint, "paint_color"));
        auto material = field(paint, "material_type");
        require(paint.size() == 3 && index >= 0 && index < 8 && indices.insert(index).second && !rgb.empty() && !material.empty(),
                Error::Slice);
        result.push_back({static_cast<unsigned>(index), material, rgb});
    }
    return result;
}

void validate_slice(const PrintRequest& request)
{
    require(request.gcode && !request.gcode->empty() && request.gcode->size() <= max_job, Error::Slice);
    std::string_view bytes   = *request.gcode;
    const auto&      profile = request.profile;
    require(supported_model(profile.model) && !profile.machine.empty() && !profile.nozzle.empty(), Error::Slice);
    auto footer = bytes.substr(bytes.size() - std::min(bytes.size(), size_t(256 * 1024)));
    require(line(footer, "; printer_model = ") == profile.model && line(footer, "; printer_settings_id = ") == profile.machine &&
                line(footer, "; nozzle_diameter = ") == profile.nozzle && slice_paints(bytes) == request.paints,
            Error::Slice);
}
} // namespace SlicerKlein::App::Lan
