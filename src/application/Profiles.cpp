// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "Profiles.hpp"
#include <nlohmann/json.hpp>
#include <glib.h>
#include <glib/gi18n.h>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <set>
#include <sstream>
#include <stdexcept>

namespace SlicerKlein::App {
namespace {
using Json    = nlohmann::json;
using Catalog = std::map<std::string, Json>;
std::string scalar(const Json& object, const std::string& key)
{
    if (!object.contains(key))
        return {};
    auto& v = object.at(key);
    if (v.is_array())
        return v.empty() ? "" : v.front().get<std::string>();
    return v.is_string() ? v.get<std::string>() : v.dump();
}

Catalog load(const fs::path& folder, std::map<std::string, BedAssets>* beds = nullptr)
{
    Catalog source, resolved;
    for (auto& file : fs::directory_iterator(folder)) {
        if (file.path().extension() != ".json")
            continue;
        auto raw = Json::parse(std::ifstream(file.path()), nullptr, false);
        if (!raw.is_object())
            continue;
        auto name = scalar(raw, "name");
        if (beds && scalar(raw, "type") == "machine_model") {
            // Resolve filenames exclusively from the installed catalog. Project overrides never supply paths.
            auto asset = [&](const char* key) -> fs::path {
                if (!raw.contains(key) || !raw.at(key).is_string())
                    return {};
                fs::path file = raw.at(key).get<std::string>();
                if (file.empty() || file.has_parent_path() || file == "." || file == "..")
                    return {};
                return folder.parent_path() / file;
            };
            (*beds)[name] = {asset("bed_model"), asset("bed_texture")};
            continue;
        }
        source[name] = std::move(raw);
    }
    for (auto& [name, item] : source) {
        if (scalar(item, "instantiation") != "true")
            continue;
        Json                  profile = item;
        std::set<std::string> seen{name};
        std::string           parent = scalar(item, "inherits");
        while (!parent.empty() && source.count(parent) && seen.insert(parent).second) {
            Json base = source.at(parent);
            parent    = scalar(base, "inherits");
            base.update(profile);
            profile = std::move(base);
        }
        if (!parent.empty())
            continue;
        profile["inherits"] = "";
        resolved[name]      = std::move(profile);
    }
    return resolved;
}

std::vector<std::string> compatible(const Catalog& profiles, const std::string& machine)
{
    std::vector<std::string> result;
    for (auto& [name, item] : profiles) {
        if (!item.contains("compatible_printers"))
            continue;
        auto& names = item.at("compatible_printers");
        if (std::find(names.begin(), names.end(), machine) != names.end())
            result.push_back(name);
    }
    return result;
}
bool contains(const std::vector<std::string>& names, const std::string& value)
{
    return std::find(names.begin(), names.end(), value) != names.end();
}
std::string preferred(const std::vector<std::string>& choices,
                      const std::string&              requested,
                      const std::string&              machine,
                      const std::string&              fallback)
{
    // Some defaults refer to a different machine. Only consider exact compatible IDs.
    if (contains(choices, requested))
        return requested;
    auto separator = requested.find('@');
    if (separator != requested.npos) {
        auto equivalent = requested.substr(0, separator + 1) + machine;
        if (contains(choices, equivalent))
            return equivalent;
    }
    return contains(choices, fallback) ? fallback : choices.front();
}

bool has_tool_change(const Json& machine)
{
    // Older single-spool profiles also set single_extruder_multi_material, but
    // either have no change script or just pause for a manual swap (M600).
    if (scalar(machine, "single_extruder_multi_material") != "1")
        return false;
    std::istringstream script(scalar(machine, "change_filament_gcode"));
    std::string        line;
    while (std::getline(script, line)) {
        std::istringstream command(line.substr(0, line.find(';')));
        std::string        tool;
        if (command >> tool && (tool == "T[next_extruder]" || tool == "T{next_extruder}"))
            return true;
    }
    return false;
}

void write(const fs::path& path, Json object)
{
    object.erase("post_process");
    std::ofstream out(path);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out << object.dump();
    out.close();
}
} // namespace
struct Profiles::Data
{
    Catalog machine, process, filament;
};

std::string decimal(double number)
{
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << number;
    return s.str();
}

Profiles::Profiles(const fs::path& directory) : resource_root(directory.parent_path().parent_path()), data(std::make_shared<Data>())
{
    std::map<std::string, BedAssets> beds;
    data->machine  = load(directory / "machine", &beds);
    data->filament = load(directory / "filament");
    data->process  = load(directory / "process");
    for (auto& [name, m] : data->machine) {
        try {
            auto area = m.value("printable_area", Json::array());
            if (area.size() != 4 || area.front() != "0x0")
                continue;
            std::string corner = area.at(2);
            Machine     item;
            item.name    = name;
            item.model   = scalar(m, "printer_model");
            item.assets  = beds[item.model];
            item.nozzle  = scalar(m, "nozzle_diameter");
            item.bed     = Vec(std::stof(corner), std::stof(corner.substr(corner.find('x') + 1)), std::stof(scalar(m, "printable_height")));
            item.minimum = std::stod(scalar(m, "min_layer_height"));
            item.maximum = std::stod(scalar(m, "max_layer_height"));
            item.filaments = compatible(data->filament, name);
            item.processes = compatible(data->process, name);
            if (item.filaments.empty() || item.processes.empty())
                continue;
            item.filament     = preferred(item.filaments, scalar(m, "default_filament_profile"), name, "Anycubic PLA @" + name);
            item.process      = preferred(item.processes, scalar(m, "default_print_profile"), name, "0.20mm Standard @" + name);
            item.tool_changes = has_tool_change(m);
            printers[name]    = std::move(item);
        } catch (const std::exception& e) {
            // One damaged installed profile must not hide every other printer.
            g_warning("Ignoring printer profile %s: %s", name.c_str(), e.what());
        }
    }
    if (printers.empty())
        throw std::runtime_error("No compatible printer, nozzle and material profiles were found.");
}

const Machine& Profiles::machine(const Project& p) const
{
    if (!printers.count(p.machine))
        throw std::runtime_error("The exact printer and nozzle profile is missing: " + p.machine);
    return printers.at(p.machine);
}

Project Profiles::defaults() const
{
    // Preserve the reference setup when installed. Never substitute a different
    // profile for a machine explicitly selected by a user or a saved project.
    auto it = printers.find("Anycubic Kobra 4 0.4 nozzle");
    if (it == printers.end())
        it = std::find_if(printers.begin(), printers.end(), [](auto& entry) { return entry.second.nozzle == "0.4"; });
    return defaults((it == printers.end() ? printers.begin() : it)->first);
}

Project Profiles::defaults(const std::string& name) const
{
    Project p;
    p.machine     = name;
    const auto& m = machine(p);
    p.filament    = m.filament;
    p.process     = m.process;
    return p;
}

std::string Profiles::value(const Project& p, const std::string& key) const
{
    if (p.overrides.count(key))
        return p.overrides.at(key);
    std::string s = scalar(data->process.at(p.process), key);
    if (s.empty())
        s = scalar(data->filament.at(p.filament), key);
    if (s == "nil" && key.rfind("filament_", 0) == 0)
        s = scalar(data->machine.at(p.machine), key.substr(9));
    if (s.empty())
        s = scalar(data->machine.at(p.machine), key);
    if (s.empty())
        return s;
    if (s.back() == '%')
        s.pop_back();
    return s;
}

bool Profiles::material_field(const std::string& key)
{
    return key.rfind("filament_", 0) == 0 || key.rfind("nozzle_temperature", 0) == 0 || key.find("fan") != key.npos ||
           key.find("plate_temp") != key.npos || key.find("pressure_advance") != key.npos;
}

void Profiles::save_setup(const Project& p, const fs::path& path) const
{
    validate(p);
    Json data = {{"colors", p.colors},     {"materials", p.materials}, {"version", 1}, {"machine", p.machine}, {"process", p.process},
                 {"filament", p.filament}, {"overrides", p.overrides}};
    fs::create_directories(path.parent_path());
    auto text               = data.dump(2);
    g_autoptr(GError) error = nullptr;
    if (!g_file_set_contents_full(path.c_str(), text.data(), text.size(), G_FILE_SET_CONTENTS_CONSISTENT, 0600, &error))
        throw std::runtime_error(error->message);
}

Project Profiles::load_setup(const fs::path& path) const
{
    auto data = Json::parse(std::ifstream(path));
    if (data.at("version") != 1)
        throw std::runtime_error("Unsupported print setup version.");
    auto p      = defaults(data.at("machine"));
    p.filament  = data.at("filament");
    p.process   = data.at("process");
    p.overrides = data.at("overrides").get<Properties>();
    p.colors    = data.value("colors", decltype(p.colors){});
    p.materials = data.value("materials", decltype(p.materials){});
    validate(p);
    return p;
}

bool Field::accepts(const std::string& value) const
{
    if (!options.empty())
        return std::any_of(options.begin(), options.end(), [&](auto& entry) { return entry.first == value; });
    std::istringstream input(value);
    input.imbue(std::locale::classic());
    double number;
    return (input >> number) && input.eof() && std::isfinite(number) && number >= minimum && number <= maximum &&
           (step < 1 || std::floor(number) == number);
}

// Pair display labels with serialized PrintConfig keys. Only expose edits with known units and ranges.
std::vector<Field> Profiles::fields(const Project& p) const
{
    auto&              m = machine(p);
    std::vector<Field> fields =
        {{N_("Basics"), "sparse_infill_density", N_("Infill (%)"), N_("Higher values add material inside the model."), 0, 100, 1},
         {N_("Basics"), "enable_support", N_("Generate support"), N_("Add temporary structures under overhangs.")},
         {N_("Quality"), "layer_height", N_("Layer height (mm)"), N_("Thinner layers show finer detail and take longer."), m.minimum,
          m.maximum, 0.01},
         {N_("Quality"), "initial_layer_print_height", N_("First layer (mm)"), N_("Height of the layer touching the plate."), m.minimum,
          m.maximum, 0.01},
         {N_("Quality"),
          "seam_position",
          N_("Seam"),
          N_("Where each perimeter starts."),
          0,
          0,
          0,
          {{"aligned", N_("Aligned")}, {"nearest", N_("Nearest")}, {"back", N_("Back")}, {"random", N_("Random")}}},
         {N_("Quality"),
          "ironing_type",
          N_("Ironing"),
          N_("Smooth flat surfaces with an additional pass."),
          0,
          0,
          0,
          {{"no ironing", N_("Off")}, {"top", N_("Top surfaces")}, {"topmost", N_("Topmost only")}, {"solid", N_("All solid layers")}}},
         {N_("Quality"),
          "wall_generator",
          N_("Wall generator"),
          N_("Choose the perimeter algorithm."),
          0,
          0,
          0,
          {{"classic", N_("Classic")}, {"arachne", N_("Arachne")}}},
         {N_("Quality"), "elefant_foot_compensation", N_("Elephant foot (mm)"), N_("Shrink the outer edge of the first layer."), 0, 1, 0.01},
         {N_("Quality"), "detect_thin_wall", N_("Detect thin walls"), N_("Retain fine features with the classic generator.")},
         {N_("Quality"), "xy_contour_compensation", N_("Outer contour (mm)"), N_("Adjust horizontal dimensions of the shell."), -1, 1, 0.01},
         {N_("Quality"), "xy_hole_compensation", N_("Hole compensation (mm)"), N_("Adjust the size of holes in the horizontal plane."), -1,
          1, 0.01},
         {N_("Strength"), "wall_loops", N_("Wall loops"), N_("More perimeter lines make the shell thicker."), 1, 30},
         {N_("Strength"), "top_shell_layers", N_("Top layers"), N_("Solid layers covering the infill."), 0, 50},
         {N_("Strength"), "bottom_shell_layers", N_("Bottom layers"), N_("Solid layers at the base."), 0, 50},
         {N_("Strength"),
          "sparse_infill_pattern",
          N_("Infill pattern"),
          N_("Structure inside the shell."),
          0,
          0,
          0,
          {{"grid", N_("Grid")},
           {"gyroid", N_("Gyroid")},
           {"cubic", N_("Cubic")},
           {"adaptivecubic", N_("Adaptive cubic")},
           {"rectilinear", N_("Rectilinear")},
           {"triangles", N_("Triangles")},
           {"honeycomb", N_("Honeycomb")},
           {"concentric", N_("Concentric")},
           {"lightning", N_("Lightning")},
           {"crosshatch", N_("Cross hatch")}}},
         {N_("Support"),
          "support_type",
          N_("Support shape"),
          N_("Automatically locate overhangs."),
          0,
          0,
          0,
          {{"normal(auto)", N_("Normal")}, {"tree(auto)", N_("Tree")}}},
         {N_("Support"), "support_on_build_plate_only", N_("Build plate only"), N_("Avoid starting support on the model.")},
         {N_("Support"), "support_threshold_angle", N_("Threshold angle (°)"), N_("Support surfaces below this angle."), 0, 90},
         {N_("Support"), "support_top_z_distance", N_("Top gap (mm)"), N_("Space between support and the model."), 0, 2, 0.01},
         {N_("Support"), "support_bottom_z_distance", N_("Bottom gap (mm)"), N_("Clearance below a support structure."), 0, 2, 0.01},
         {N_("Support"), "support_base_pattern_spacing", N_("Base spacing (mm)"), N_("Set the distance between support lines."), 0.1, 10,
          0.1},
         {N_("Support"), "support_interface_top_layers", N_("Top interface layers"), N_("Dense layers between supports and the model."), 0,
          12},
         {N_("Support"), "support_object_xy_distance", N_("Side gap (mm)"), N_("Horizontal clearance around the model."), 0, 4, 0.01},
         {N_("Adhesion"),
          "brim_type",
          N_("Brim"),
          N_("Add a thin edge to improve adhesion."),
          0,
          0,
          0,
          {{"auto_brim", N_("Automatic")},
           {"no_brim", N_("Off")},
           {"outer_only", N_("Outer")},
           {"inner_only", N_("Inner")},
           {"outer_and_inner", N_("Outer and inner")},
           {"brim_ears", N_("Ears")}}},
         {N_("Adhesion"), "brim_width", N_("Brim width (mm)"), N_("Width of the edge around the model."), 0, 50, 0.5},
         {N_("Adhesion"), "skirt_loops", N_("Skirt loops"), N_("Prime the nozzle around the model."), 0, 20},
         {N_("Speed"), "initial_layer_speed", N_("First layer (mm/s)"), N_("Move slower to improve adhesion."), 1, 300},
         {N_("Speed"), "outer_wall_speed", N_("Outer wall (mm/s)"), N_("Speed on visible walls."), 1, 600},
         {N_("Speed"), "inner_wall_speed", N_("Inner wall (mm/s)"), N_("Speed on internal walls."), 1, 600},
         {N_("Speed"), "sparse_infill_speed", N_("Infill (mm/s)"), N_("Speed inside the shell."), 1, 600},
         {N_("Speed"), "travel_speed", N_("Travel (mm/s)"), N_("Movement without extrusion."), 1, 600},
         {N_("Speed"), "bridge_speed", N_("Bridges (mm/s)"), N_("Speed across unsupported gaps."), 1, 300},
         {N_("Speed"), "top_surface_speed", N_("Top surface (mm/s)"), N_("Speed on the final layer."), 1, 600},
         {N_("Speed"), "default_acceleration", N_("Acceleration (mm/s²)"), N_("Acceleration for printing moves."), 100, 30000, 100},
         {N_("Speed"), "initial_layer_acceleration", N_("First layer (mm/s²)"), N_("Acceleration on the build plate."), 100, 30000, 100},
         {N_("Speed"), "inner_wall_acceleration", N_("Inner walls (mm/s²)"), N_("Acceleration on internal walls."), 0, 30000, 100},
         {N_("Speed"), "outer_wall_acceleration", N_("Outer walls (mm/s²)"), N_("Lower values can reduce visible ringing."), 0, 30000, 100},
         {N_("Speed"), "support_speed", N_("Supports (mm/s)"), N_("Movement while printing support structures."), 1, 600},
         {N_("Speed"), "internal_solid_infill_speed", N_("Solid infill (mm/s)"), N_("Speed on solid internal layers."), 1, 600},
         {N_("Filament"), "filament_retraction_length", N_("Retraction (mm)"), N_("Pull filament back before travelling."), 0, 4, 0.01},
         {N_("Filament"), "filament_flow_ratio", N_("Flow ratio"), N_("Extrusion multiplier for this material."), 0.5, 1.5, 0.01},
         {N_("Filament"), "filament_max_volumetric_speed", N_("Flow limit (mm³/s)"), N_("Maximum volume extruded each second."), 1, 80,
          0.5}};
    auto add = [&](const char* group, std::string key, const char* label, const char* tip, double min = 0, double max = 1,
                   double step = 1) { fields.push_back({group, key, label, tip, min, max, step}); };
    fields.insert(fields.end(),
                  {{N_("Quality"),
                    "wall_sequence",
                    N_("Wall order"),
                    N_("Choose which perimeter prints first."),
                    0,
                    0,
                    0,
                    {{"inner wall/outer wall", N_("Inner first")},
                     {"outer wall/inner wall", N_("Outer first")},
                     {"inner-outer-inner wall", N_("Inner, outer, inner")}}},
                   {N_("Quality"),
                    "seam_slope_type",
                    N_("Scarf seam"),
                    N_("Taper the start and end of each wall."),
                    0,
                    0,
                    0,
                    {{"none", N_("Off")}, {"external", N_("Outside")}, {"all", N_("All")}}},
                   {N_("Support"),
                    "support_interface_pattern",
                    N_("Contact pattern"),
                    N_("Shape of the surface touching the model."),
                    0,
                    0,
                    0,
                    {{"auto", N_("Automatic")}, {"rectilinear", N_("Straight")}, {"concentric", N_("Concentric")}, {"grid", N_("Grid")}}},
                   {N_("Special modes"),
                    "print_sequence",
                    N_("Print order"),
                    N_("Check toolhead clearance before sequential printing."),
                    0,
                    0,
                    0,
                    {{"by layer", N_("By layer")}, {"by object", N_("By object")}}},
                   {N_("Special modes"),
                    "fuzzy_skin",
                    N_("Fuzzy skin"),
                    N_("Add a textured finish."),
                    0,
                    0,
                    0,
                    {{"none", N_("Off")}, {"external", N_("Outside")}, {"all", N_("All contours")}, {"allwalls", N_("All walls")}}}});
    for (auto key : {"top_surface_pattern", "bottom_surface_pattern"})
        fields.push_back({N_("Quality"),
                          key,
                          key[0] == 't' ? N_("Top pattern") : N_("Bottom pattern"),
                          N_("Visible solid layer pattern."),
                          0,
                          0,
                          0,
                          {{"monotonic", N_("Monotonic")},
                           {"monotonicline", N_("Monotonic line")},
                           {"rectilinear", N_("Straight")},
                           {"concentric", N_("Concentric")}}});
    for (auto [key, label] :
         std::initializer_list<std::pair<const char*, const char*>>{{"line_width", N_("Default (mm)")},
                                                                    {"initial_layer_line_width", N_("First layer (mm)")},
                                                                    {"outer_wall_line_width", N_("Outer wall (mm)")},
                                                                    {"inner_wall_line_width", N_("Inner wall (mm)")},
                                                                    {"sparse_infill_line_width", N_("Infill (mm)")},
                                                                    {"support_line_width", N_("Support (mm)")},
                                                                    {"top_surface_line_width", N_("Top surface (mm)")},
                                                                    {"internal_solid_infill_line_width", N_("Solid infill (mm)")}})
        add(N_("Line width"), key, label, N_("Extruded strand width, zero uses the automatic width."), 0, 2, .01);
    add(N_("Quality"), "ironing_flow", N_("Ironing flow (%)"), N_("Material added during the smoothing pass."), 0, 100);
    add(N_("Quality"), "ironing_spacing", N_("Ironing spacing (mm)"), N_("Gap between smoothing passes."), .01, 2, .01);
    add(N_("Quality"), "ironing_speed", N_("Ironing speed (mm/s)"), N_("Speed during the smoothing pass."), 1, 300);
    add(N_("Quality"), "bridge_flow", N_("Bridge flow"), N_("Extrusion ratio over open space."), .1, 2, .01);
    add(N_("Quality"), "bridge_no_support", N_("Skip supports under bridges"), N_("Leave spans unsupported."));
    add(N_("Strength"), "top_shell_thickness", N_("Top thickness (mm)"), N_("Minimum solid material above infill."), 0, 20, .1);
    add(N_("Strength"), "bottom_shell_thickness", N_("Bottom thickness (mm)"), N_("Minimum solid material below infill."), 0, 20, .1);
    add(N_("Support"), "tree_support_branch_angle", N_("Tree angle (°)"), N_("Maximum lean of each branch."), 0, 85);
    add(N_("Support"), "tree_support_branch_diameter", N_("Branch diameter (mm)"), N_("Thickness of a supporting branch."), .2, 15, .1);
    add(N_("Support"), "tree_support_branch_distance", N_("Branch spacing (mm)"), N_("Distance between branches."), .1, 20, .1);
    add(N_("Support"), "support_interface_spacing", N_("Interface spacing (mm)"), N_("Gap between lines touching the model."), 0, 5, .05);
    add(N_("Support"), "support_interface_bottom_layers", N_("Bottom interface layers"), N_("Use −1 to follow the top interface."), -1, 12);
    add(N_("Adhesion"), "raft_layers", N_("Raft layers"), N_("Print a removable base. Zero turns it off."), 0, 12);
    add(N_("Adhesion"), "raft_contact_distance", N_("Raft gap (mm)"), N_("Separation between the raft and model."), 0, 2, .01);
    add(N_("Adhesion"), "raft_expansion", N_("Raft expansion (mm)"), N_("Extra base beyond the model."), 0, 30, .1);
    add(N_("Special modes"), "spiral_mode", N_("Spiral vase"), N_("Use one model, a single wall, no top layers, supports or infill."));
    add(N_("Special modes"), "fuzzy_skin_thickness", N_("Texture depth (mm)"), N_("Maximum displacement of a wall point."), .01, 1, .01);
    add(N_("Special modes"), "fuzzy_skin_point_distance", N_("Texture spacing (mm)"), N_("Average distance between texture points."), .05,
        5, .05);
    for (auto [key, title] :
         std::initializer_list<std::pair<const char*, const char*>>{{"bridge_acceleration", N_("Bridge acceleration (mm/s²)")},
                                                                    {"top_surface_acceleration", N_("Top acceleration (mm/s²)")},
                                                                    {"travel_acceleration", N_("Travel acceleration (mm/s²)")},
                                                                    {"sparse_infill_acceleration", N_("Infill acceleration (mm/s²)")},
                                                                    {"internal_solid_infill_acceleration",
                                                                     N_("Solid infill acceleration (mm/s²)")}})
        add(N_("Speed"), key, title, N_("Zero uses the default print acceleration."), 0, 30000, 100);
    add(N_("Speed"), "default_junction_deviation", N_("Junction deviation (mm)"), N_("Cornering tolerance on supported firmware."), 0, 1,
        .001);
    for (auto [key, title] :
         std::initializer_list<std::pair<const char*, const char*>>{{"machine_max_speed_x", N_("X speed (mm/s)")},
                                                                    {"machine_max_speed_y", N_("Y speed (mm/s)")},
                                                                    {"machine_max_speed_z", N_("Z speed (mm/s)")},
                                                                    {"machine_max_speed_e", N_("Extruder speed (mm/s)")},
                                                                    {"machine_max_acceleration_x", N_("X acceleration (mm/s²)")},
                                                                    {"machine_max_acceleration_y", N_("Y acceleration (mm/s²)")},
                                                                    {"machine_max_acceleration_z", N_("Z acceleration (mm/s²)")},
                                                                    {"machine_max_acceleration_e", N_("Extruder acceleration (mm/s²)")},
                                                                    {"machine_max_acceleration_travel", N_("Travel acceleration (mm/s²)")},
                                                                    {"machine_max_acceleration_extruding",
                                                                     N_("Print acceleration (mm/s²)")},
                                                                    {"machine_max_acceleration_retracting",
                                                                     N_("Retraction acceleration (mm/s²)")}}) {
        auto limit = scalar(data->machine.at(p.machine), key);
        if (!limit.empty() && std::stod(limit) >= 1)
            add(N_("Printer limits"), key, title, N_("Maximum in normal mode. Limited to the installed printer rating."), 1,
                std::stod(limit));
    }
    add(N_("Speed"), "enable_overhang_speed", N_("Slow down on overhangs"), N_("Reduce speed as less of the wall is supported."));
    for (int i = 1; i <= 4; ++i) {
        auto key = "overhang_" + std::to_string(i) + "_4_speed";
        if (scalar(data->process.at(p.process), key).find('%') == std::string::npos)
            fields.push_back({N_("Speed"), key, std::to_string((i - 1) * 25) + "–" + std::to_string(i * 25) + N_("% overhang (mm/s)"),
                              N_("Limit for this overhang range."), 0, 600});
    }
    for (auto [key, label] : std::initializer_list<std::pair<const char*, const char*>>{{"default_jerk", N_("Default (mm/s)")},
                                                                                        {"outer_wall_jerk", N_("Outer wall (mm/s)")},
                                                                                        {"inner_wall_jerk", N_("Inner wall (mm/s)")},
                                                                                        {"infill_jerk", N_("Infill (mm/s)")},
                                                                                        {"travel_jerk", N_("Travel (mm/s)")},
                                                                                        {"initial_layer_jerk", N_("First layer (mm/s)")}})
        add(N_("Jerk"), key, label, N_("Instantaneous speed change at corners."), 0, 30, .1);
    add(N_("Filament"), "filament_cost", N_("Cost per kg"), N_("Used for the price estimate."), 0, 10000, .01);
    add(N_("Filament"), "filament_density", N_("Density (g/cm³)"), N_("Used to estimate weight."), .1, 10, .01);
    add(N_("Filament"), "filament_retraction_speed", N_("Retraction speed (mm/s)"), N_("Speed of pulling filament back."), 1, 100);
    add(N_("Filament"), "filament_z_hop", N_("Z hop (mm)"), N_("Lift for travel moves."), 0, 5, .01);
    add(N_("Filament"), "enable_pressure_advance", N_("Pressure advance"), N_("Compensate for pressure changes during acceleration."));
    add(N_("Filament"), "pressure_advance", N_("Pressure advance factor"), N_("Use the value calibrated for this spool."), 0, 1, .001);
    add(N_("Filament"), "textured_plate_temp_initial_layer", N_("Textured PEI first layer (°C)"), N_("Bed temperature for adhesion."), 0,
        100);
    add(N_("Filament"), "textured_plate_temp", N_("Textured PEI bed (°C)"), N_("Bed temperature after the first layer."), 0, 100);
    add(N_("Cooling"), "close_fan_the_first_x_layers", N_("Layers without cooling"), N_("Keep the fan off for adhesion."), 0, 50);
    add(N_("Cooling"), "full_fan_speed_layer", N_("Full cooling layer"), N_("Reach normal cooling on this layer."), 0, 100);
    add(N_("Cooling"), "overhang_fan_speed", N_("Overhang fan (%)"), N_("Extra cooling for unsupported walls."), 0, 100);
    if (supports_slots(p)) {
        add(N_("Support"), "support_filament", N_("Support slot"), N_("Zero follows the current material."), 0, 8);
        add(N_("Support"), "support_interface_filament", N_("Contact slot"), N_("Zero follows the current material."), 0, 8);
        add(N_("Purging"), "enable_prime_tower", N_("Prime tower"), N_("Stabilize extrusion after a filament change."));
        add(N_("Purging"), "prime_tower_width", N_("Tower width (mm)"), N_("Set the tower footprint."), 10, 100);
        add(N_("Purging"), "prime_tower_brim_width", N_("Tower brim (mm)"), N_("Add adhesion around the tower."), 0, 20, .5);
        add(N_("Purging"), "prime_volume", N_("Prime volume (mm³)"), N_("Material used to refill the nozzle."), 1, 300);
        add(N_("Purging"), "flush_into_objects", N_("Flush into objects"),
            N_("Use sacrificial objects for purging. Colors can mix inside them."));
        add(N_("Purging"), "flush_into_infill", N_("Flush into infill"), N_("Reuse purge material inside the model."));
        add(N_("Purging"), "flush_into_support", N_("Flush into supports"), N_("Reuse purge material in removable supports."));
    }
    // The engine resolves each nozzle-specific field separately. Some presets
    // provide a specialized print temperature but a generic first layer or fan.
    const auto& material = data->filament.at(p.filament);
    auto        type     = scalar(data->machine.at(p.machine), "nozzle_type");
    std::string suffix   = type == "brass" ? "_BRASS" : type == "hardened_steel" ? "_HS" : "";
    auto        key_for  = [&](const std::string& key) {
        auto value = scalar(material, key + suffix);
        return value.empty() || value == "nil" ? key : key + suffix;
    };
    add(N_("Cooling"), key_for("fan_min_speed"), N_("Minimum fan (%)"), N_("Part cooling for long layers."), 0, 100);
    add(N_("Cooling"), key_for("fan_max_speed"), N_("Maximum fan (%)"), N_("Part cooling for short layers."), 0, 100);
    add(N_("Cooling"), key_for("fan_cooling_layer_time"), N_("Cooling threshold (s)"), N_("Increase cooling below this layer time."), 0,
        300);
    auto low  = scalar(material, key_for("nozzle_temperature_range_low"));
    auto high = scalar(material, key_for("nozzle_temperature_range_high"));
    if (!low.empty() && !high.empty()) {
        add(N_("Filament"), key_for("nozzle_temperature_initial_layer"), N_("First layer (°C)"), N_("Nozzle temperature for adhesion."),
            std::stod(low), std::stod(high));
        add(N_("Filament"), key_for("nozzle_temperature"), N_("Other layers (°C)"), N_("Nozzle temperature after the first layer."),
            std::stod(low), std::stod(high));
    }
    Project base;
    base.machine  = p.machine;
    base.process  = p.process;
    base.filament = p.filament;
    fields.erase(std::remove_if(fields.begin(), fields.end(), [&](auto& field) { return !field.accepts(value(base, field.key)); }),
                 fields.end());
    return fields;
}

bool Profiles::import_settings(Project& project, const std::string& text) const
{
    // Foreign settings can contain scripts and printer commands. Only take known IDs
    // and values the user could enter through the normal controls.
    auto source = Json::parse(text, nullptr, false);
    if (!source.is_object())
        return false;
    try {
        Project candidate  = project;
        candidate.machine  = scalar(source, "printer_settings_id");
        candidate.filament = scalar(source, "filament_settings_id");
        candidate.process  = scalar(source, "print_settings_id");
        candidate.overrides.clear();
        if (!printers.count(candidate.machine) || !source.at("filament_settings_id").is_array() ||
            source.at("filament_settings_id").size() > 8)
            return false;
        auto& m = machine(candidate);
        if (m.nozzle != scalar(source, "nozzle_diameter") || !contains(m.filaments, candidate.filament) ||
            !contains(m.processes, candidate.process))
            return false;
        candidate.colors.clear();
        candidate.materials.clear();
        unsigned id = 0;
        for (auto& material : source.at("filament_settings_id")) {
            ++id;
            if (material != candidate.filament)
                candidate.materials[id] = material.get<std::string>();
            if (source.contains("filament_colour") && source.at("filament_colour").is_array() && source.at("filament_colour").size() >= id)
                candidate.colors[id] = source.at("filament_colour").at(id - 1).get<std::string>();
        }
        for (auto& field : fields(candidate)) {
            auto input = scalar(source, field.key);
            if (!input.empty() && input.back() == '%')
                input.pop_back();
            if (field.accepts(input) && input != value(candidate, field.key))
                candidate.overrides[field.key] = input;
        }
        validate(candidate);
        project = std::move(candidate);
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

bool Profiles::supports_slots(const Project& p) const
{
    return machine(p).tool_changes && scalar(data->filament.at(p.filament), "filament_type") == "PLA";
}

std::vector<std::string> Profiles::compatible_slots(const Project& p) const
{
    std::vector<std::string> choices;
    if (!supports_slots(p))
        return choices;
    for (auto& name : machine(p).filaments)
        if (scalar(data->filament.at(name), "filament_type") == "PLA")
            choices.push_back(name);
    return choices;
}

unsigned Profiles::slot_count(const Project& p)
{
    unsigned count = p.plate().slots();
    for (auto key : {"support_filament", "support_interface_filament"})
        if (p.overrides.count(key))
            count = std::max(count, unsigned(std::stoul(p.overrides.at(key))));
    return count;
}

bool Profiles::object_field(const std::string& key)
{
    static const std::set<std::string> keys = {"sparse_infill_density", "wall_loops",       "layer_height",
                                               "outer_wall_speed",      "inner_wall_speed", "top_shell_layers",
                                               "bottom_shell_layers",   "enable_support",   "fuzzy_skin",
                                               "flush_into_objects"};
    return keys.count(key);
}

std::set<std::string> Profiles::adapt_settings(Project& p, const Project& previous) const
{
    std::set<std::string> removed;
    auto&                 m       = machine(p);
    auto                  options = fields(p);
    bool                  slots   = supports_slots(p);
    if (!slots)
        p.materials.clear();
    if (p.materials != previous.materials && !previous.materials.empty())
        removed.insert(_("Additional filament profiles"));
    if (p.commands != previous.commands && !previous.commands.empty())
        removed.insert(_("Custom printer commands"));
    if (p.machine != previous.machine || p.filament != previous.filament)
        p.commands_approved = false;
    auto filter = [&](Properties& properties, bool local) {
        for (auto it = properties.begin(); it != properties.end();) {
            auto field = std::find_if(options.begin(), options.end(), [&](auto& f) { return it->first == f.key; });
            if (field == options.end() || !field->accepts(it->second) ||
                (local && material_field(it->first) && (p.filament != previous.filament || p.machine != previous.machine))) {
                removed.insert(field == options.end() ? it->first : _(field->label.c_str()));
                it = properties.erase(it);
            } else
                ++it;
        }
    };
    filter(p.overrides, false);
    for (auto& pl : p.plates) {
        filter(pl.overrides, true);
        if (slots && p.machine != previous.machine && (pl.tower_x >= m.bed.x() || pl.tower_y >= m.bed.y())) {
            removed.insert(_("Prime tower position"));
            const Plate initial{};
            pl.tower_x = initial.tower_x;
            pl.tower_y = initial.tower_y;
        }
        if (!slots) {
            if (!pl.purge.empty() || !pl.first_order.empty() || !pl.layer_orders.empty())
                removed.insert(_("Purging and filament order"));
            pl.purge.clear();
            pl.first_order.clear();
            pl.layer_orders.clear();
        }
        for (auto it = pl.changes.begin(); it != pl.changes.end();) {
            if (it->first > m.bed.z() || (!slots && it->second > 0)) {
                removed.insert(_("Layer actions"));
                it = pl.changes.erase(it);
            } else
                ++it;
        }
        for (auto it = pl.custom.begin(); it != pl.custom.end();) {
            if (it->first > m.bed.z()) {
                removed.insert(_("Custom layer commands"));
                it = pl.custom.erase(it);
            } else
                ++it;
        }
        for (auto& part : pl.parts) {
            if (!slots) {
                if (part.slot != 1)
                    removed.insert(_("Filament assignments"));
                part.slot = 1;
                for (auto it = part.facets.begin(); it != part.facets.end();) {
                    if (it->second[0])
                        removed.insert(_("Painted colors"));
                    it->second[0] = 0;
                    if (it->second == Paint{})
                        it = part.facets.erase(it);
                    else
                        ++it;
                }
            }
            filter(part.overrides, true);
            for (auto& v : part.volumes) {
                if (!slots && v.slot) {
                    removed.insert(_("Part filament assignments"));
                    v.slot = 0;
                }
                filter(v.overrides, true);
            }
            if (std::any_of(part.curve.begin(), part.curve.end(),
                            [&](auto& point) { return point.second < m.minimum || point.second > m.maximum; })) {
                removed.insert(_("Variable layer height"));
                part.curve.clear();
            }
            for (auto it = part.ranges.begin(); it != part.ranges.end();) {
                filter(it->settings, true);
                if (it->settings.empty() || it->high > m.bed.z()) {
                    removed.insert(_("Height ranges"));
                    it = part.ranges.erase(it);
                } else
                    ++it;
            }
        }
    }
    return removed;
}

bool Profiles::plate_field(const std::string& key)
{
    static const std::set<std::string> allowed = {"sparse_infill_density",
                                                  "wall_loops",
                                                  "layer_height",
                                                  "outer_wall_speed",
                                                  "inner_wall_speed",
                                                  "top_shell_layers",
                                                  "bottom_shell_layers",
                                                  "enable_support",
                                                  "fuzzy_skin",
                                                  "flush_into_objects",
                                                  "print_sequence",
                                                  "spiral_mode",
                                                  "filament_flow_ratio",
                                                  "filament_retraction_length",
                                                  "pressure_advance",
                                                  "enable_pressure_advance",
                                                  "filament_max_volumetric_speed",
                                                  "outer_wall_jerk",
                                                  "outer_wall_acceleration",
                                                  "nozzle_temperature",
                                                  "nozzle_temperature_BRASS",
                                                  "nozzle_temperature_HS"};
    return allowed.count(key);
}

const std::set<std::string> Profiles::command_keys = {"machine_start_gcode", "machine_end_gcode",     "before_layer_change_gcode",
                                                      "layer_change_gcode",  "change_filament_gcode", "template_custom_gcode"};

void Profiles::validate(const Project& p) const
{
    auto& m = machine(p);
    if (!contains(m.processes, p.process) || !contains(m.filaments, p.filament))
        throw std::runtime_error("Choose a material and process compatible with this nozzle.");
    const auto choices = compatible_slots(p);
    for (auto& [slot, name] : p.materials)
        if (slot < 2 || slot > 8 || !supports_slots(p) || !contains(choices, name))
            throw std::runtime_error("Select compatible PLA profiles for the additional slots.");
    for (auto& [slot, color] : p.colors)
        if (!slot || slot > 8 || color.size() != 7 || color[0] != '#' || color.find_first_not_of("0123456789ABCDEFabcdef", 1) != color.npos)
            throw std::runtime_error("Use an RGB color for each slot.");
    auto options = fields(p);
    enum class Scope { Global, Plate, Object };
    auto check = [&](const Properties& settings, Scope scope) {
        for (auto& [key, v] : settings) {
            auto it = std::find_if(options.begin(), options.end(), [&name = key](auto& f) { return f.key == name; });
            if ((scope == Scope::Plate && !plate_field(key)) || (scope == Scope::Object && !object_field(key)) || it == options.end() ||
                !it->accepts(v))
                throw std::runtime_error("Unsupported setting or value: " + key);
        }
    };
    check(p.overrides, Scope::Global);
    for (auto& [key, command] : p.commands) {
        if (!command_keys.count(key) || command.size() > 65536 || command.find('\0') != command.npos)
            throw std::runtime_error("Invalid custom printer commands.");
    }
    for (auto& plate : p.plates) {
        check(plate.overrides, Scope::Plate);
        if (plate.bed_type != "Textured PEI Plate" && plate.bed_type != "High Temp Plate" && plate.bed_type != "Cool Plate")
            throw std::runtime_error("Unknown plate surface.");
        auto count = plate.slots();
        for (auto key : {"support_filament", "support_interface_filament"})
            if (p.overrides.count(key))
                count = std::max(count, unsigned(std::stoul(p.overrides.at(key))));
        if (count > 1 && (plate.tower_x >= m.bed.x() || plate.tower_y >= m.bed.y()))
            throw std::runtime_error("Place the prime tower inside the bed.");
        if (!(plate.tower_x >= 0 && plate.tower_x <= 1000 && plate.tower_y >= 0 && plate.tower_y <= 1000))
            throw std::runtime_error("Invalid tower coordinates.");
        for (auto& [key, v] : plate.purge)
            if (key >= 64 || v > 1000 || key / 8 == key % 8)
                throw std::runtime_error("Invalid purge volume.");
        if (count > 8 || (count > 1 && !supports_slots(p)))
            throw std::runtime_error(_("Multiple slots require a printer with automatic filament changes and a compatible PLA profile."));
        for (auto& [z, command] : plate.custom)
            if (!(z > 0 && z <= m.bed.z()) || plate.changes.count(z) || command.empty() || command.size() > 4096 ||
                command.find('\0') != command.npos)
                throw std::runtime_error("Invalid layer command.");
        for (auto& [height, slot] : plate.changes)
            if (!(height > 0 && height <= m.bed.z()) || slot > 8 || (slot && !supports_slots(p)))
                throw std::runtime_error("Invalid layer change.");
        auto check_order = [count](std::vector<unsigned> order) {
            if (order.size() != count)
                throw std::runtime_error("Update the filament order for this plate.");
            std::sort(order.begin(), order.end());
            for (unsigned i = 0; i < order.size(); ++i)
                if (order[i] != i + 1)
                    throw std::runtime_error("Include each filament slot exactly once.");
        };
        if (!plate.first_order.empty())
            check_order(plate.first_order);
        if (plate.layer_orders.size() > 100)
            throw std::runtime_error("Too many filament order ranges.");
        unsigned previous = 1;
        for (auto& range : plate.layer_orders) {
            if (range.from <= previous || range.to < range.from || range.to > 100000)
                throw std::runtime_error("Start at layer two or higher. Filament order ranges must not overlap.");
            check_order(range.slots);
            previous = range.to;
        }
        for (auto& part : plate.parts) {
            if (part.slot < 1 || part.slot > 8 || (!supports_slots(p) && part.slot != 1))
                throw std::runtime_error("Invalid filament slot.");
            for (auto& [face, s] : part.facets)
                if (face >= part.mesh->size() / 3 || s[0] > 8 || (!supports_slots(p) && s[0]) || s[1] > 2 || s[2] > 2 || s[3] > 2)
                    throw std::runtime_error("Invalid painted region.");
            part.check_transform();
            part.check_volumes();
            for (auto& v : part.volumes) {
                if (v.slot > 1 && !supports_slots(p))
                    throw std::runtime_error("Select PLA for a multicolor part.");
                check(v.overrides, Scope::Object);
            }
            check(part.overrides, Scope::Object);
            if (!part.curve.empty()) {
                if (part.curve.size() < 2 || part.curve.size() > 4096 || part.curve.front().first != 0 || part.curve.back().first != 1)
                    throw std::runtime_error("Invalid layer height curve.");
                double last = -1;
                for (auto& [z, h] : part.curve) {
                    if (!(z > last && z <= 1 && h >= m.minimum && h <= m.maximum))
                        throw std::runtime_error("Layer height curve is outside the nozzle limits.");
                    last = z;
                }
            }
            float last = 0;
            for (auto& range : part.ranges) {
                if (!(range.low >= last && range.high > range.low && range.high <= m.bed.z()))
                    throw std::runtime_error("Height ranges must be ordered and cannot overlap.");
                check(range.settings, Scope::Object);
                last = range.high;
            }
        }
    }
}

namespace {
void apply(Json& object, const Properties& edits)
{
    for (auto& [key, value] : edits) {
        if (!object.contains(key))
            continue;
        std::string original = scalar(object, key);
        auto        edited   = value + (!original.empty() && original.back() == '%' ? "%" : "");
        if (object[key].is_array())
            object[key][0] = edited;
        else
            object[key] = edited;
    }
}
} // namespace
void Profiles::prepare(const Project& p, const fs::path& dir) const
{
    validate(p);
    Json machine = data->machine.at(p.machine), process = data->process.at(p.process);
    if (!p.commands_approved && (!p.commands.empty() || !p.plate().custom.empty()))
        throw std::runtime_error("Review and approve the custom printer commands in Output Settings before slicing.");
    for (auto& [key, v] : p.commands)
        machine[key] = v;
    machine["default_print_profile"]    = p.process;
    machine["default_filament_profile"] = Json::array({p.filament});
    apply(machine, p.overrides);
    apply(process, p.overrides);
    apply(process, p.plate().overrides);
    if (scalar(process, "spiral_mode") == "1") {
        process["wall_loops"]             = "1";
        process["top_shell_layers"]       = "0";
        process["sparse_infill_density"]  = "0%";
        process["enable_support"]         = "0";
        process["enforce_support_layers"] = "0";
        process["detect_thin_wall"]       = "0";
    }
    write(dir / "machine.json", machine);
    write(dir / "process.json", process);
    for (unsigned i = 1; i <= slot_count(p); ++i) {
        Json filament = data->filament.at(p.material(i));
        if (p.material(i) == p.filament) {
            apply(filament, p.overrides);
            apply(filament, p.plate().overrides);
        }
        write(dir / (i == 1 ? "filament.json" : "filament-" + std::to_string(i) + ".json"), filament);
    }
}

std::string Profiles::vendor_settings(const Project& p, ProjectFormat format, const Profiles* profiles)
{
    const bool native = format == ProjectFormat::Native;
    if (!native) {
        if (!profiles)
            throw std::runtime_error(_("Exporting an Anycubic project requires installed profiles."));
        profiles->validate(p);
        if (!p.commands_approved && !p.commands.empty())
            throw std::runtime_error("Review custom printer commands before sharing.");
    }

    // Saving a document does not require the profiles to be installed.
    const auto* data  = profiles ? profiles->data.get() : nullptr;
    unsigned    slots = slot_count(p);
    for (auto& plate : p.plates)
        slots = std::max(slots, plate.slots(native));
    if (native) {
        for (auto& [slot, color] : p.colors)
            slots = std::max(slots, slot);
        for (auto& [slot, material] : p.materials)
            slots = std::max(slots, slot);
    }
    if (slots > 8)
        throw std::runtime_error(_("Invalid 3MF project settings."));
    // A partial array would put settings for a later filament in the wrong slot.
    bool have_materials = data && data->filament.count(p.filament);
    for (unsigned i = 2; i <= slots && have_materials; ++i)
        have_materials = data->filament.count(p.material(i));

    Json settings = Json::object();
    if (profiles && profiles->printers.count(p.machine))
        settings = data->machine.at(p.machine);
    if (data && data->process.count(p.process))
        settings.update(data->process.at(p.process));
    if (have_materials)
        settings.update(data->filament.at(p.filament));
    settings.erase("post_process");
    // Missing commands can trigger generic vendor defaults. Keep the printer's stock code until approval.
    if (p.commands_approved)
        for (auto& [key, v] : p.commands)
            settings[key] = v;
    apply(settings, p.overrides);
    if (!native) {
        apply(settings, p.plate().overrides);
        settings["curr_bed_type"] = p.plate().bed_type;
    }
    settings["filament_settings_id"] = Json::array();
    settings["filament_colour"]      = Json::array();
    if (native) {
        settings["printer_settings_id"] = p.machine;
        settings["print_settings_id"]   = p.process;
        settings["wipe_tower_x"]        = Json::array();
        settings["wipe_tower_y"]        = Json::array();
        for (auto& plate : p.plates) {
            settings["wipe_tower_x"].push_back(Json(plate.tower_x).dump());
            settings["wipe_tower_y"].push_back(Json(plate.tower_y).dump());
        }
    } else if (slots > 1) {
        settings["wipe_tower_x"]         = Json::array({decimal(p.plate().tower_x)});
        settings["wipe_tower_y"]         = Json::array({decimal(p.plate().tower_y)});
        settings["flush_volumes_matrix"] = Json::array();
        for (unsigned a = 0; a < slots; a++)
            for (unsigned b = 0; b < slots; b++) {
                unsigned key       = 8 * a + b;
                auto&    overrides = p.plate().purge;
                unsigned volume    = a == b ? 0 : overrides.count(key) ? overrides.at(key) : 280;
                settings["flush_volumes_matrix"].push_back(std::to_string(volume));
            }
    }
    for (unsigned i = 1; i <= slots; ++i) {
        auto material = have_materials ? data->filament.at(p.material(i)) : Json::object();
        if (p.material(i) == p.filament) {
            apply(material, p.overrides);
            if (!native)
                apply(material, p.plate().overrides);
        }
        for (auto& [key, v] : material.items()) {
            if (key == "compatible_printers" || key == "filament_settings_id" || !v.is_array() || v.size() != 1)
                continue;
            if (i == 1)
                settings[key] = Json::array();
            settings[key].push_back(v.front());
        }
        settings["filament_settings_id"].push_back(p.material(i));
        settings["filament_colour"].push_back(slot_color(p, i));
    }

    if (native) {
        // PresetBundle orders the semicolon-separated lists by process, filament slots, then printer.
        std::vector<std::string> changed(slots + 2);
        auto                     mark = [&](unsigned index, const std::string& key) {
            auto& list = changed[index];
            if (!list.empty())
                list += ';';
            list += key;
        };
        for (auto& [key, value] : p.overrides) {
            bool printer = key.rfind("machine_", 0) == 0;
            if (material_field(key)) {
                if (!settings.contains(key))
                    settings[key] = std::vector<std::string>(slots, value);
                for (unsigned i = 1; i <= slots; ++i)
                    if (p.material(i) == p.filament)
                        mark(i, key);
            } else {
                if (!settings.contains(key)) {
                    if (printer)
                        settings[key] = Json::array({value});
                    else
                        settings[key] = value + (key == "sparse_infill_density" || key == "ironing_flow" ? "%" : "");
                }
                mark(printer ? slots + 1 : 0, key);
            }
        }
        // Dense vendor arrays also contain defaults. Mark explicit selections even when they equal the default.
        for (auto& [slot, color] : p.colors)
            mark(slot, "filament_colour");
        for (auto& [slot, material] : p.materials)
            mark(slot, "filament_settings_id");
        if (p.commands_approved)
            for (auto& [key, command] : p.commands)
                mark(slots + 1, key);
        settings["different_settings_to_system"] = changed;
    }
    return settings.dump();
}

Vec Profiles::restore_settings(Project& p, const std::string& text)
{
    auto settings         = Json::parse(text);
    p.machine             = settings.at("printer_settings_id");
    p.process             = settings.at("print_settings_id");
    const auto& materials = settings.at("filament_settings_id");
    const auto& colors    = settings.at("filament_colour");
    const auto& changed   = settings.at("different_settings_to_system");
    if (!materials.is_array() || materials.empty() || materials.size() > 8 || !colors.is_array() || colors.size() != materials.size() ||
        !changed.is_array() || changed.size() != materials.size() + 2)
        throw std::runtime_error(_("Invalid 3MF project settings."));
    p.filament = materials.at(0);
    for (size_t i = 0; i < changed.size(); ++i) {
        std::istringstream keys(changed.at(i).get<std::string>());
        std::string        key;
        while (std::getline(keys, key, ';')) {
            if (key == "filament_colour")
                p.colors[i] = colors.at(i - 1).get<std::string>();
            else if (key == "filament_settings_id")
                p.materials[i] = materials.at(i - 1).get<std::string>();
            else if (!key.empty() && !command_keys.count(key) && key != "post_process") {
                if (!settings.contains(key))
                    throw std::runtime_error(_("Invalid 3MF project settings."));
                auto value = scalar(settings, key);
                if (!value.empty() && value.back() == '%')
                    value.pop_back();
                p.overrides[key] = value;
            }
        }
    }
    for (size_t i = 0; i < p.plates.size(); ++i) {
        p.plates[i].tower_x = std::stof(settings.at("wipe_tower_x").at(i).get<std::string>());
        p.plates[i].tower_y = std::stof(settings.at("wipe_tower_y").at(i).get<std::string>());
    }
    // Plate offsets must follow the saved bed, even if the installed printer has changed.
    if (!settings.contains("printable_area"))
        return Vec::Zero();
    auto corner = settings.at("printable_area").at(2).get<std::string>();
    return {std::stof(corner), std::stof(corner.substr(corner.find('x') + 1)), 0};
}
} // namespace SlicerKlein::App
