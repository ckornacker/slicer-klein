// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "Controller.hpp"
#include "Geometry.hpp"
#include <algorithm>
#include <cmath>
#include <glib/gi18n.h>
#include <stdexcept>
namespace SlicerKlein::App {
void append_plate(Project& p, std::string name, bool duplicate)
{
    if (p.plates.size() >= 256)
        throw std::invalid_argument(_("Too many plates."));
    Plate next = duplicate ? p.plate() : Plate{};
    next.name  = std::move(name);
    if (duplicate) {
        next.locked = false;
        next.id     = session_id();
        for (auto& part : next.parts)
            part.id = session_id();
    }
    p.plates.push_back(std::move(next));
    p.active = p.plates.size() - 1;
}

void remove_plate(Project& p)
{
    if (p.plates.size() <= 1 || p.plate().locked)
        throw std::invalid_argument(_("Keep one plate and unlock before removing."));
    p.plates.erase(p.plates.begin() + p.active);
    p.active = std::min(p.active, p.plates.size() - 1);
}

void move_plate(Project& p, size_t index)
{
    if (index >= p.plates.size())
        throw std::out_of_range(_("Unknown plate index."));
    auto first = p.plates.begin();
    if (index < p.active)
        std::rotate(first + index, first + p.active, first + p.active + 1);
    else if (index > p.active)
        std::rotate(first + p.active, first + p.active + 1, first + index + 1);
    p.active = index;
}

void set_layer_action(Project& p, double z, std::optional<unsigned> slot, std::optional<std::string> command)
{
    auto& plate = p.plate();
    if (plate.locked || !(z > 0) || !std::isfinite(z) || (slot && *slot > 8) || (command && (slot || command->empty())))
        throw std::invalid_argument(_("Choose a valid layer and at most one action."));
    plate.changes.erase(z);
    plate.custom.erase(z);
    if (command) {
        plate.custom[z]     = std::move(*command);
        p.commands_approved = false;
    } else if (slot)
        plate.changes[z] = *slot;
}

SlicePlan::SlicePlan(const History& h, std::optional<size_t> plate)
    : snapshot(h.project), document(h.document_id()), generation(h.generation()), all(!plate)
{
    if (plate) {
        if (*plate >= snapshot.plates.size())
            throw std::out_of_range(_("Unknown plate index."));
        indices.push_back(*plate);
    } else {
        for (size_t i = 0; i < snapshot.plates.size(); ++i)
            if (!snapshot.plates[i].parts.empty())
                indices.push_back(i);
    }
    if (indices.empty())
        throw std::invalid_argument(_("No populated plates."));
}

Results SlicePlan::run(const Profiles&                       profiles,
                       const fs::path&                       engine,
                       const std::atomic_bool&               cancel,
                       std::function<void(int, std::string)> progress) const
{
    auto    input = snapshot;
    Results batch;
    for (auto index : indices) {
        if (cancel)
            throw std::runtime_error("Cancelled");
        input.active = index;
        auto update  = [&](int percent, std::string text) {
            if (progress)
                progress(int((batch.size() * 100 + std::clamp(percent, 0, 100)) / indices.size()),
                         all ? input.plate().name + "  ·  " + text : text);
        };
        try {
            auto result = slice(profiles, input, engine, cancel, update);
            batch.emplace(index, std::make_shared<Result>(std::move(result)));
        } catch (const std::exception& e) {
            if (all)
                throw std::runtime_error(input.plate().name + " — " + e.what());
            throw;
        }
    }
    return batch;
}

void SlicePlan::publish(const History& h, Results& results, const Results& batch) const
{
    if (h.document_id() != document || h.generation() != generation)
        throw std::runtime_error(_("Document changed since slicing started. Slice again."));
    if (batch.size() != indices.size())
        throw std::runtime_error(_("Incomplete slice batch."));
    auto next = all ? Results{} : results;
    for (auto index : indices) {
        auto result = batch.find(index);
        if (result == batch.end() || !result->second || !h.project.same_slice(snapshot, index) ||
            h.project.plates[index].id != snapshot.plates[index].id)
            throw std::runtime_error(_("Slice inputs changed. Slice again."));
        next[index] = result->second;
    }
    results.swap(next);
}

bool prepare_edit(const Profiles& profiles, Project& next)
{
    bool reset = false;
    for (auto& pl : next.plates) {
        auto count = pl.slots();
        for (auto key : {"support_filament", "support_interface_filament"})
            if (next.overrides.count(key))
                count = std::max(count, unsigned(std::stoul(next.overrides.at(key))));
        if ((!pl.first_order.empty() && pl.first_order.size() != count) ||
            std::any_of(pl.layer_orders.begin(), pl.layer_orders.end(), [count](auto& range) { return range.slots.size() != count; })) {
            pl.first_order.clear();
            pl.layer_orders.clear();
            reset = true;
        }
    }
    profiles.validate(next);
    return reset;
}
void commit_edit(History& history, Results& results, Project next)
{
    for (auto it = results.begin(); it != results.end();) {
        if (!next.same_slice(history.project, it->first))
            it = results.erase(it);
        else
            ++it;
    }
    history.commit(std::move(next));
}
int intersect_plate(const Plate& plate, const Eigen::Vector3d& start, const Eigen::Vector3d& dir, int* face, Vec* point, int only)
{
    double nearest = 1;
    int    hit     = -1;
    for (size_t i = 0; i < plate.parts.size(); ++i) {
        if (only >= 0 && int(i) != only)
            continue;
        Bounds box  = plate.parts[i].bounds();
        double near = 0, far = nearest;
        for (int k = 0; k < 3; ++k) {
            if (std::abs(dir[k]) < 1e-6f) {
                if (start[k] < box.min()[k] || start[k] > box.max()[k])
                    far = -1;
                continue;
            }
            double a = (box.min()[k] - start[k]) / dir[k], b = (box.max()[k] - start[k]) / dir[k];
            near = std::max(near, std::min(a, b));
            far  = std::min(far, std::max(a, b));
        }
        if (near > far || near >= nearest)
            continue;
        // A distant ray can hit a long, very narrow triangle. Keep the cross
        // products and barycentric weights in double precision until the final hit.
        const auto&           part      = plate.parts[i];
        const Eigen::Affine3d world     = part.transform().cast<double>();
        const auto            transform = world.inverse();
        const Eigen::Vector3d ray = transform.linear() * dir, origin = transform * start;
        const auto&           mesh = *part.mesh;
        for (size_t j = 0; j < mesh.size(); j += 3) {
            const Eigen::Vector3d vertex = mesh[j].cast<double>();
            const Eigen::Vector3d u = mesh[j + 1].cast<double>() - vertex, v = mesh[j + 2].cast<double>() - vertex;
            const Eigen::Vector3d p   = ray.cross(v);
            double                det = u.dot(p);
            if (std::abs(det) < 1e-8)
                continue;
            const Eigen::Vector3d t = origin - vertex;
            double                a = t.dot(p) / det;
            if (a < 0 || a > 1)
                continue;
            const Eigen::Vector3d q = t.cross(u);
            double                b = ray.dot(q) / det;
            if (b < 0 || a + b > 1)
                continue;
            double depth = v.dot(q) / det;
            if (depth > 0 && depth < nearest) {
                nearest = depth;
                hit     = i;
                if (face)
                    *face = int(j / 3);
                if (point)
                    *point = (world * (vertex + a * u + b * v)).cast<float>();
            }
        }
    }
    return hit;
}

void calibration_plates(
    Project& p, const Profiles& profiles, const std::string& key, const std::string& name, const std::vector<std::string>& values)
{
    if (values.empty() || values.size() + p.plates.size() > 256)
        throw std::invalid_argument("Check the number of calibration plates.");
    auto fields = profiles.fields(p);
    auto field  = std::find_if(fields.begin(), fields.end(), [&](const Field& item) { return item.key == key; });
    if (field == fields.end() || std::any_of(values.begin(), values.end(), [&](const auto& value) { return !field->accepts(value); }))
        throw std::invalid_argument("Choose calibration values in the supported profile range.");
    auto calibration = profiles.resources() / "calib";
    auto model       = primitive(Shape::Box, 25, 10);
    auto fixture     = [&](auto path) {
        auto part = load_mesh(calibration / path);
        part.source.clear();
        return part;
    };
    if (key == "filament_retraction_length")
        model = cut(fixture("retraction/retraction_tower.stl"), 2, 15.4f)[0];
    if (key == "outer_wall_speed")
        model = cut(fixture("vfa/VFA.stl"), 2, 10.01f)[0];
    if (key == "outer_wall_acceleration" || key == "outer_wall_jerk")
        model = fixture("input_shaping/fast_tower_test.stl");
    if (key == "pressure_advance")
        model = cut(fixture("pressure_advance/tower_with_seam.stl"), 2, 12)[0];
    if (key == "filament_flow_ratio")
        model = primitive(Shape::Box, 30, 2);
    double speed = 0;
    if (key == "filament_max_volumetric_speed") {
        model         = resize_model(model, {6, 1, 1});
        double height = std::stod(profiles.value(p, "layer_height"));
        double width  = std::stod(profiles.value(p, "outer_wall_line_width"));
        // The slicer models a deposited line as a rectangle with round ends.
        auto area    = height * (width - height * (1 - M_PI / 4));
        speed        = std::ceil(std::stod(values.back()) / area);
        double limit = std::min(
            {600., std::stod(profiles.value(p, "machine_max_speed_x")), std::stod(profiles.value(p, "machine_max_speed_y"))});
        if (!(speed >= 1 && speed <= limit))
            throw std::runtime_error(_("Use a thicker layer or a lower flow to stay within the printer’s speed limit."));
    }
    p.active = p.plates.size();
    for (auto& v : values) {
        if (key.rfind("nozzle_temperature", 0) == 0) {
            auto temp = std::stoi(v);
            if (temp % 5 != 0)
                throw std::runtime_error(_("Choose temperatures in steps of 5 °C to match the engraved labels."));
            auto  tower = fixture("temperature_tower/temperature_tower.stl");
            float low   = (350 - temp) * 2 + .001f;
            model       = cut(cut(tower, 2, low + 10)[0], 2, low)[1];
        }
        model.id   = session_id();
        model.name = name + " " + v;
        Plate plate{model.name, {model}, 0};
        plate.overrides[key] = v;
        if (key == "pressure_advance")
            plate.overrides["enable_pressure_advance"] = "1";
        if (speed > 0)
            plate.overrides["outer_wall_speed"] = decimal(speed);
        if (speed > 0 || key == "outer_wall_speed" || key == "filament_retraction_length" || key == "pressure_advance") {
            plate.overrides["top_shell_layers"]      = "0";
            plate.overrides["sparse_infill_density"] = "0";
            plate.overrides["wall_loops"]            = key == "filament_retraction_length" ? "2" : "1";
        }
        plate.arrange(profiles.machine(p).bed);
        p.plates.push_back(std::move(plate));
    }
    profiles.validate(p);
}
} // namespace SlicerKlein::App
