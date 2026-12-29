// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "Workspace.hpp"
#include "AtomicFile.hpp"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <glib/gi18n.h>
#include <numeric>
#include <sstream>
#include <stdexcept>
#include <tuple>

namespace SlicerKlein::App {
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

// Native projects store exactly these transforms. Check edits with the same
// rule as the reader, so that everything a user can save can also be reopened.
void Part::check_transform() const
{
    // Copies and Fill can place models far outside the bed. Leave room to move them back.
    constexpr float reach = 1e6f;
    if (!position.allFinite() || !rotation.allFinite() || !std::isfinite(scale) || scale < .01f || scale > 100 || position.z() < 0 ||
        rotation.cwiseAbs().maxCoeff() > 360 || position.cwiseAbs().maxCoeff() > reach)
        throw std::runtime_error(_("A model has an invalid position, rotation or scale. Check its values in Transform."));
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
void Plate::move_selection(Vec delta)
{
    for (size_t i = 0; i < parts.size(); ++i)
        if (includes(i))
            delta.z() = std::max(delta.z(), -parts[i].position.z());
    for (size_t i = 0; i < parts.size(); ++i)
        if (includes(i))
            parts[i].position += delta;
}

namespace {
bool possible_base(const Bounds& base, const Bounds& top)
{
    return base.min().z() < top.min().z() && base.max().z() + .001f >= top.min().z() &&
           (base.min().head<2>().array() < top.max().head<2>().array()).all() &&
           (base.max().head<2>().array() > top.min().head<2>().array()).all();
}
} // namespace

// Keep stacks together during packing without linking the models in the project.
std::vector<std::vector<size_t>> Plate::placement_groups(size_t first_added) const
{
    std::vector<size_t> root(parts.size());
    std::iota(root.begin(), root.end(), 0);
    auto find = [&](size_t i) {
        while (root[i] != i) {
            root[i] = root[root[i]];
            i       = root[i];
        }
        return i;
    };
    for (size_t i = 0; i < parts.size(); ++i) {
        if (!parts[i].printable || parts[i].position.z() == 0)
            continue;
        auto top = parts[i].bounds();
        // A pasted stack starts at the same coordinates as the original.
        // Only group models from the same side of the insertion boundary.
        for (size_t j = 0; j < parts.size(); ++j) {
            if ((i < first_added) != (j < first_added) || !parts[j].printable || i == j)
                continue;
            auto other = parts[j].bounds();
            if (possible_base(other, top) || (other.min().z() == top.min().z() && other.intersects(top)))
                root[find(i)] = find(j);
        }
    }
    std::vector<std::vector<size_t>> groups;
    std::vector<size_t>              group(parts.size(), parts.size());
    for (size_t i = 0; i < parts.size(); ++i) {
        auto& id = group[find(i)];
        if (id == parts.size()) {
            id = groups.size();
            groups.emplace_back();
        }
        groups[id].push_back(i);
    }
    return groups;
}

void Plate::arrange(const Vec& bed, float gap, bool rotate, size_t first_added)
{
    float  x = 0, y = 0, row = 0;
    Bounds used;
    for (auto& group : placement_groups(first_added)) {
        Bounds box;
        for (auto i : group)
            box.extend(parts[i].bounds());
        Vec size = box.sizes();
        if (rotate && ((x + size.x() > bed.x() && x + size.y() <= bed.x()) || (size.y() > size.x() && x + size.y() <= bed.x()))) {
            auto center = box.center().eval();
            box.setEmpty();
            for (auto i : group) {
                auto& p        = parts[i];
                Vec   delta    = p.position - center;
                p.position.x() = center.x() - delta.y();
                p.position.y() = center.y() + delta.x();
                p.rotation.z() = std::fmod(p.rotation.z() + 90, 360.f);
                box.extend(p.bounds());
            }
            size = box.sizes();
        }
        if (x > 0 && x + size.x() > bed.x()) {
            x = 0;
            y += row + gap;
            row = 0;
        }
        for (auto i : group) {
            parts[i].position.head<2>() += Eigen::Vector2f(x, y) - box.min().head<2>();
            used.extend(parts[i].bounds());
        }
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
    auto   groups = plate().placement_groups();
    auto   models = plate().parts;
    size_t target = active;
    plate().parts.clear();
    plate().choose(-1);
    for (auto& group : groups) {
        auto& current = plates[target];
        auto  append  = [&](Plate& destination) {
            size_t first = destination.parts.size();
            for (auto i : group)
                destination.parts.push_back(models[i]);
            destination.arrange(bed, gap, rotate, first);
        };
        append(current);
        if (!current.issue(bed).empty() && current.parts.size() > group.size()) {
            current.parts.erase(current.parts.end() - group.size(), current.parts.end());
            current.arrange(bed, gap, rotate);
            if (plates.size() >= 256)
                throw std::runtime_error("Too many plates.");
            target = plates.size();
            plates.push_back({"Plate " + std::to_string(target + 1), {}, -1});
            plates.back().overrides = plates[active].overrides;
            append(plates.back());
        }
        if (!plates[target].issue(bed).empty())
            throw std::runtime_error("A model does not fit on the bed.");
        plates[target].choose(0);
    }
}
unsigned Plate::slots(bool include_disabled) const
{
    unsigned count = 1;
    for (auto& part : parts)
        if (include_disabled || part.printable) {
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
    std::vector<Bounds> boxes;
    for (const auto& part : parts) {
        if (!part.printable)
            continue;
        auto box = part.bounds();
        if (!box.sizes().allFinite() || box.min().z() < 0 || (box.min().array() < -0.001f).any() ||
            (box.max().array() > bed.array() + 0.001f).any())
            return _("A model extends beyond the print volume. Move it, scale it down or use another plate.");
        if (box.min().z() == 0)
            for (auto& other : boxes)
                if (other.min().z() == 0 && box.intersects(other))
                    return _("Model bounds overlap. Arrange the plate or move the models apart.");
        boxes.push_back(box);
    }
    if (!parts.empty() && boxes.empty())
        return "Enable printing for at least one model.";
    // Keep interactive checks cheap. The slicing worker checks actual surface
    // contact, including holes and steps inside a candidate base's bounds.
    for (auto& box : boxes) {
        if (box.min().z() > 0 && std::none_of(boxes.begin(), boxes.end(), [&](auto& other) { return possible_base(other, box); }))
            return _("A model is floating. Use Drop to Bed or Place on Model in Transform.");
    }
    return {};
}

std::string slot_color(const Project& p, unsigned slot)
{
    static const std::array<const char*, 8> colors = {"#FC7A30", "#3D9EF7", "#4FC487", "#BD7DF2",
                                                      "#D9385E", "#F5BF38", "#38BDC7", "#C4C4C4"};
    return p.colors.count(slot) ? p.colors.at(slot) : colors.at(slot - 1);
}

std::string session_id()
{
    g_autofree char* id = g_uuid_string_random();
    return id;
}

std::string display_name(const fs::path& path)
{
    g_autofree char* name = g_filename_display_name(path.c_str());
    return name;
}

static void unique_ids(Project& next)
{
    std::set<std::string> seen;
    auto                  ensure = [&](std::string& id) {
        if (!seen.insert(id).second)
            id = session_id();
    };
    for (auto& plate : next.plates) {
        ensure(plate.id);
        for (auto& part : plate.parts)
            ensure(part.id);
    }
}

History History::snapshot() const
{
    History copy;
    copy.project  = project;
    copy.changes  = changes;
    copy.document = document;
    copy.saved    = saved;
    copy.revision = revision;
    copy.serial   = serial;
    return copy;
}

void History::open(Project next, bool is_saved)
{
    unique_ids(next);
    document = session_id();
    ++changes;
    past.clear();
    future.clear();
    project  = std::move(next);
    revision = ++serial;
    saved    = is_saved ? revision : 0;
}

void History::commit(Project next)
{
    unique_ids(next);
    ++changes;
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
    ++changes;
    future.push_back({std::move(project), revision});
    project  = std::move(past.back().project);
    revision = past.back().id;
    past.pop_back();
}

void History::redo()
{
    if (!can_redo())
        return;
    ++changes;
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
    Part part{display_name(path.filename()), mesh};
    part.source = path;
    return part;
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

void export_stl(const fs::path& path, const Part& part, const std::atomic_bool* cancel)
{
    AtomicFile file(path);
    write_stl(file.path(), part, cancel);
    file.commit();
}
} // namespace SlicerKlein::App
