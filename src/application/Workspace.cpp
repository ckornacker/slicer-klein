#include "Workspace.hpp"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <tuple>

namespace Slic3r::App {
namespace {
constexpr size_t max_vertices = 15000000;
Bounds           extents(const Mesh& mesh, const Eigen::Matrix3f& matrix)
{
    Bounds box;
    for (const Vec& v : mesh)
        box.extend(matrix * v);
    return box;
}

Eigen::Matrix3f orientation(const Part& part)
{
    Vec a = part.rotation * float(M_PI / 180.);
    return (Eigen::AngleAxisf(a.z(), Vec::UnitZ()) * Eigen::AngleAxisf(a.y(), Vec::UnitY()) * Eigen::AngleAxisf(a.x(), Vec::UnitX()))
        .toRotationMatrix();
}
} // namespace

void Part::check_volumes() const
{
    if (volumes.empty())
        return;
    size_t total = 0;
    bool   solid = false;
    for (auto& volume : volumes) {
        if (!volume.triangles || volume.triangles > mesh->size() / 3 - total || volume.slot > 8 || volume.role < Role::Solid ||
            volume.role > Role::Block)
            throw std::runtime_error("Invalid model part.");
        solid |= volume.role == Role::Solid;
        total += volume.triangles;
    }
    if (!solid || total != mesh->size() / 3 || volumes.size() > 4096)
        throw std::runtime_error("A model needs at least one printable part and complete geometry.");
}

bool Part::has_modifiers() const
{
    return std::any_of(volumes.begin(), volumes.end(), [](auto& v) { return v.role != Role::Solid; });
}
void Part::place(float x, float y) { position = Vec(x, y, 0); }

Bounds Part::oriented_bounds() const
{
    if (local.isEmpty() || cached_rotation != rotation || cached_mesh.lock() != mesh) {
        cached_mesh     = mesh;
        local           = extents(*mesh, orientation(*this));
        cached_rotation = rotation;
    }
    return {local.min() * scale, local.max() * scale};
}

Eigen::Affine3f Part::transform() const
{
    Eigen::Matrix3f matrix = orientation(*this) * scale;
    Bounds          box    = oriented_bounds();
    Vec             offset = box.center();
    offset.z()             = box.min().z();
    return Eigen::Translation3f(position - offset) * matrix;
}

Bounds Part::bounds() const
{
    Vec half = oriented_bounds().sizes() * 0.5f;
    return {position - Vec(half.x(), half.y(), 0), position + Vec(half.x(), half.y(), half.z() * 2)};
}

Part* Plate::selection() { return selected < 0 ? nullptr : &parts.at(selected); }

void Plate::choose(int index, bool extend)
{
    if (index < -1 || index >= int(parts.size()))
        throw std::out_of_range("Unknown model");
    if (!extend || selected < 0 || index < 0)
        additional.clear();
    else if (index == selected && !additional.empty()) {
        index = *additional.begin();
        additional.erase(index);
    } else if (additional.erase(index))
        return;
    else if (selected != index)
        additional.insert(selected);
    selected = index;
}
std::vector<Part> Plate::chosen() const
{
    std::vector<Part> result;
    if (selected >= 0)
        result.push_back(parts.at(selected));
    for (auto index : additional)
        result.push_back(parts.at(index));
    return result;
}
void Plate::remove_selected()
{
    for (int i = int(parts.size()) - 1; i >= 0; --i)
        if (includes(i))
            parts.erase(parts.begin() + i);
    choose(std::min(selected, int(parts.size()) - 1));
}
void Plate::arrange(const Vec& bed, float gap, bool rotate)
{
    float  x = 0, y = 0, row = 0;
    Bounds used;
    for (Part& p : parts) {
        Vec size = p.bounds().sizes();
        if (rotate && ((x + size.x() > bed.x() && x + size.y() <= bed.x()) || (size.y() > size.x() && x + size.y() <= bed.x()))) {
            p.rotation.z() = std::fmod(p.rotation.z() + 90, 360.f);
            size           = p.bounds().sizes();
        }
        if (x > 0 && x + size.x() > bed.x()) {
            x = 0;
            y += row + gap;
            row = 0;
        }
        p.place(x + size.x() / 2, y + size.y() / 2);
        used.extend(p.bounds());
        row = std::max(row, size.y());
        x += size.x() + gap;
    }
    for (Part& p : parts)
        p.position.head<2>() += bed.head<2>() * 0.5f - used.center().head<2>();
}

// Keep cached output only if every input to the plate job is unchanged.
// Meshes are immutable, so pointer identity suffices. Selection and lock are UI state.
bool Project::same_slice(const Project& other, size_t index) const
{
    auto setup = [](const Project& p) {
        return std::tie(p.machine, p.process, p.filament, p.overrides, p.colors, p.materials, p.commands, p.commands_approved);
    };
    if (index >= plates.size() || index >= other.plates.size() || setup(*this) != setup(other))
        return false;
    auto settings = [](const Plate& p) {
        return std::tie(p.name, p.overrides, p.changes, p.custom, p.first_order, p.layer_orders, p.purge, p.tower_x, p.tower_y, p.bed_type);
    };
    const auto& a = plates[index];
    const auto& b = other.plates[index];
    if (settings(a) != settings(b) || a.parts.size() != b.parts.size())
        return false;
    auto geometry = [](const Part& p) {
        return std::tie(p.name, p.mesh, p.position, p.rotation, p.scale, p.slot, p.printable, p.overrides, p.facets, p.curve);
    };
    auto volume = [](const Volume& v) { return std::tie(v.name, v.triangles, v.role, v.slot, v.overrides); };
    for (size_t i = 0; i < a.parts.size(); ++i) {
        auto& x = a.parts[i];
        auto& y = b.parts[i];
        if (geometry(x) != geometry(y) || x.volumes.size() != y.volumes.size() || x.ranges.size() != y.ranges.size())
            return false;
        for (size_t j = 0; j < x.volumes.size(); ++j)
            if (volume(x.volumes[j]) != volume(y.volumes[j]))
                return false;
        for (size_t j = 0; j < x.ranges.size(); ++j) {
            auto& u = x.ranges[j];
            auto& v = y.ranges[j];
            if (u.low != v.low || u.high != v.high || u.settings != v.settings)
                return false;
        }
    }
    return true;
}

void Project::distribute(const Vec& bed, float gap, bool rotate)
{
    auto   models = plate().parts;
    size_t target = active;
    plate().parts.clear();
    plate().choose(-1);
    for (auto& part : models) {
        auto& current = plates[target];
        current.parts.push_back(part);
        current.arrange(bed, gap, rotate);
        if (!current.issue(bed).empty() && current.parts.size() > 1) {
            current.parts.pop_back();
            current.arrange(bed, gap, rotate);
            if (plates.size() >= 256)
                throw std::runtime_error("Too many plates.");
            target = plates.size();
            plates.push_back({"Plate " + std::to_string(target + 1), {part}, 0});
            plates.back().overrides = plates[active].overrides;
            plates.back().arrange(bed, gap, rotate);
        }
        if (!plates[target].issue(bed).empty())
            throw std::runtime_error("A model does not fit on the bed.");
        plates[target].choose(0);
    }
}
unsigned Plate::slots() const
{
    unsigned count = 1;
    for (auto& part : parts)
        if (part.printable) {
            count = std::max(count, part.slot);
            for (auto& v : part.volumes)
                count = std::max(count, v.slot);
            for (auto& [face, paint] : part.facets)
                count = std::max(count, unsigned(paint[0]));
        }
    for (auto [height, id] : changes)
        count = std::max(count, id);
    return count;
}

std::string Plate::issue(const Vec& bed) const
{
    std::vector<Bounds> others;
    for (const auto& part : parts) {
        if (!part.printable)
            continue;
        auto box = part.bounds();
        if (!box.sizes().allFinite() || (box.min().array() < -0.001f).any() || (box.max().array() > bed.array() + 0.001f).any())
            return "A model extends beyond the print volume. Move it, scale it down or use another plate.";
        for (auto& other : others)
            if (box.intersects(other))
                return "Model bounds overlap. Arrange the plate or move the models apart.";
        others.push_back(box);
    }
    if (!parts.empty() && others.empty())
        return "Enable printing for at least one model.";
    return {};
}

std::string slot_color(const Project& p, unsigned slot)
{
    static const std::array<const char*, 8> colors = {"#FC7A30", "#3D9EF7", "#4FC487", "#BD7DF2",
                                                      "#D9385E", "#F5BF38", "#38BDC7", "#C4C4C4"};
    return p.colors.count(slot) ? p.colors.at(slot) : colors.at(slot - 1);
}

void History::open(Project next)
{
    past.clear();
    future.clear();
    project = std::move(next);
    saved = revision = ++serial;
}

void History::commit(Project next)
{
    past.push_back({std::move(project), revision});
    if (past.size() > 64)
        past.erase(past.begin());
    project = std::move(next);
    future.clear();
    revision = ++serial;
}

void History::undo()
{
    if (!can_undo())
        return;
    future.push_back({std::move(project), revision});
    project  = std::move(past.back().project);
    revision = past.back().id;
    past.pop_back();
}

void History::redo()
{
    if (!can_redo())
        return;
    past.push_back({std::move(project), revision});
    project  = std::move(future.back().project);
    revision = future.back().id;
    future.pop_back();
}

Part load_mesh(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
        throw std::runtime_error("Could not read the selected model.");
    in.imbue(std::locale::classic());
    std::string ext = path.extension();
    std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
    auto mesh  = std::make_shared<Mesh>();
    auto bytes = fs::file_size(path);
    if (bytes > 512 * 1024 * 1024)
        throw std::runtime_error("The model exceeds the 512 MiB import limit.");
    if (ext == ".stl" && bytes >= 84) {
        uint32_t count = 0;
        in.seekg(80);
        in.read(reinterpret_cast<char*>(&count), 4);
        if (84 + 50ull * count == bytes) {
            if (count > max_vertices / 3)
                throw std::runtime_error("Too many triangles.");
            mesh->resize(3 * count);
            for (size_t i = 0; i < mesh->size(); i += 3) {
                in.ignore(12);
                for (int j = 0; j < 3; ++j)
                    in.read(reinterpret_cast<char*>((*mesh)[i + j].data()), 12);
                in.ignore(2);
            }
            if (!in)
                throw std::runtime_error("Incomplete binary STL.");
        } else
            in.seekg(0);
    }
    if (mesh->empty()) {
        Mesh        vertices;
        std::string line;
        while (std::getline(in, line)) {
            std::istringstream row(line);
            row.imbue(std::locale::classic());
            std::string tag;
            row >> tag;
            if ((tag == "vertex" && ext == ".stl") || (tag == "v" && ext == ".obj")) {
                Vec v;
                if (!(row >> v.x() >> v.y() >> v.z()))
                    throw std::runtime_error("Invalid model vertex.");
                (ext == ".stl" ? *mesh : vertices).push_back(v);
            } else if (tag == "f" && ext == ".obj") {
                std::vector<size_t> face;
                std::string         field;
                while (row >> field && field[0] != '#') {
                    long id = std::stol(field.substr(0, field.find('/')));
                    if (id < 0)
                        id += long(vertices.size()) + 1;
                    if (id <= 0 || size_t(id) > vertices.size())
                        throw std::runtime_error("Invalid OBJ vertex index.");
                    face.push_back(id - 1);
                }
                if (face.size() < 3 || face.size() > 1024)
                    throw std::runtime_error("Invalid OBJ face.");
                for (size_t i = 2; i < face.size(); ++i)
                    for (size_t j : {size_t(0), i - 1, i})
                        mesh->push_back(vertices[face[j]]);
            }
            if (vertices.size() > max_vertices || mesh->size() > max_vertices)
                throw std::runtime_error("Too many triangles.");
        }
    }
    if (mesh->empty() || mesh->size() % 3)
        throw std::runtime_error("This file has no complete triangle mesh.");
    for (auto& v : *mesh)
        if (!v.allFinite() || v.cwiseAbs().maxCoeff() > 1e7)
            throw std::runtime_error("Invalid model coordinates.");
    Part part{path.filename().string(), mesh};
    part.source = path;
    return part;
}

// A hollow, fluted pencil cup. This sample also exercises curved walls and a solid floor.
Part sample_part()
{
    auto mesh = std::make_shared<Mesh>();
    auto ring = [](int i, float radius, float z) -> Vec {
        float a = float(2 * M_PI * (i % 192) / 192);
        return Vec(radius * std::cos(a), radius * std::sin(a), z);
    };
    for (int i = 0; i < 192; ++i) {
        auto profile = [&](int n) {
            float flute = 2.2f * std::cos(float(n * M_PI / 4));
            return Mesh{Vec::Zero(),     ring(n, 33, 0),  ring(n, 35 + flute, 4), ring(n, 42 + flute, 86),
                        ring(n, 41, 90), ring(n, 37, 90), ring(n, 30, 4),         Vec(0, 0, 4)};
        };
        auto a = profile(i), b = profile(i + 1);
        for (size_t j = 1; j < a.size(); ++j) {
            if (j > 1)
                mesh->insert(mesh->end(), {a[j - 1], b[j - 1], b[j]});
            if (j + 1 < a.size())
                mesh->insert(mesh->end(), {a[j - 1], b[j], a[j]});
        }
    }
    return {"Fluted cup", mesh};
}

void write_stl(const fs::path& file, const Part& part, const std::atomic_bool* cancel)
{
    std::ofstream out(file, std::ios::binary);
    out.exceptions(std::ios::failbit | std::ios::badbit);
    out.write(std::string(80, '\0').data(), 80);
    uint32_t count = part.mesh->size() / 3;
    out.write(reinterpret_cast<char*>(&count), 4);
    auto t = part.transform();
    for (size_t i = 0; i < part.mesh->size(); i += 3) {
        if (i % 12288 == 0 && cancel && cancel->load())
            throw std::runtime_error("Slicing cancelled.");
        Vec a = t * (*part.mesh)[i], b = t * (*part.mesh)[i + 1], c = t * (*part.mesh)[i + 2];
        Vec normal = (b - a).cross(c - a).normalized();
        for (auto& v : {normal, a, b, c})
            out.write(reinterpret_cast<const char*>(v.data()), 12);
        out.write("\0\0", 2);
    }
    out.close();
}
} // namespace Slic3r::App
