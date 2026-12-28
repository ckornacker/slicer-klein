#include "Controller.hpp"
#include "Geometry.hpp"
#include <glib/gi18n.h>
namespace SlicerKlein::App {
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
