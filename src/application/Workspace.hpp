// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <Eigen/Geometry>
#include <filesystem>
#include <array>
#include <atomic>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace SlicerKlein::App {
namespace fs     = std::filesystem;
using Vec        = Eigen::Vector3f;
using Bounds     = Eigen::AlignedBox3f;
using Mesh       = std::vector<Vec>; // Three vertices per triangle, in millimetres.
using Properties = std::map<std::string, std::string>;

struct BrushPoint
{
    int face;
    Vec hit;
};
struct HeightRange
{
    float      low, high;
    Properties settings;
};
using Paint = std::array<unsigned char, 4>; // Filament, support, seam, fuzzy skin. Zero inherits.
// Consecutive triangle spans in one immutable mesh share the object's transform.
// An empty list denotes a single printable solid.
enum class Role { Solid, Negative, Modifier, Enforce, Block };
struct Volume
{
    std::string name;
    size_t      triangles;
    Role        role = Role::Solid;
    unsigned    slot = 0; // 0 inherits the object's material
    Properties  overrides{};
};
// Ephemeral IDs travel with copies in history. They are never part of a 3MF.
std::string session_id();
// UTF-8 text for models and labels. Linux file names can contain any bytes.
std::string display_name(const fs::path& path);
struct Part
{
    std::string                 id = session_id();
    std::string                 name;
    std::shared_ptr<const Mesh> mesh;
    Vec                         position  = Vec::Zero(); // XY centre and bottom Z
    Vec                         rotation  = Vec::Zero();
    float                       scale     = 1;
    unsigned                    slot      = 1;
    bool                        printable = true;
    fs::path                    source;
    std::vector<Volume>         volumes;
    void                        check_volumes() const;
    void                        check_transform() const;
    bool                        has_modifiers() const;
    Properties                  overrides;
    std::map<unsigned, Paint>   facets;
    std::vector<HeightRange>    ranges;
    // Normalized model height and desired thickness in millimetres.
    std::vector<std::pair<double, double>> curve;
    Part(std::string name, std::shared_ptr<const Mesh> mesh) : name(std::move(name)), mesh(std::move(mesh)) {}
    Eigen::Affine3f transform() const;
    Bounds          bounds() const;
    void            place(float x, float y);

private:
    // Only the rotation changes the unscaled local bounds of an immutable mesh.
    mutable Vec                       cached_rotation = Vec::Zero();
    mutable Bounds                    local;
    mutable std::weak_ptr<const Mesh> cached_mesh;
    Bounds                            oriented_bounds() const;
};

struct LayerOrder
{
    unsigned              from, to;
    std::vector<unsigned> slots;
    bool                  operator==(const LayerOrder& other) const { return from == other.from && to == other.to && slots == other.slots; }
};

struct Plate
{
    std::string                      name;
    std::vector<Part>                parts;
    int                              selected = -1;
    std::set<int>                    additional{};
    bool                             locked = false;
    Properties                       overrides{};
    std::map<double, unsigned>       changes{};
    std::map<double, std::string>    custom{};
    std::vector<unsigned>            first_order{};
    std::vector<LayerOrder>          layer_orders{};
    std::map<unsigned, unsigned>     purge{};
    float                            tower_x = 15, tower_y = 220;
    std::string                      bed_type = "Textured PEI Plate";
    std::string                      id       = session_id();
    void                             choose(int index, bool extend = false);
    bool                             includes(int index) const { return selected == index || additional.count(index); }
    std::vector<Part>                chosen() const;
    void                             remove_selected();
    Part*                            selection();
    void                             move_selection(Vec delta);
    std::vector<std::vector<size_t>> placement_groups(size_t first_added = 0) const;
    void                             arrange(const Vec& bed, float gap = 6, bool rotate = false, size_t first_added = 0);
    unsigned                         slots(bool include_disabled = false) const;
    std::string                      issue(const Vec& bed) const;
};

struct Project
{
    std::string                     machine, process, filament;
    Properties                      overrides;
    std::map<unsigned, std::string> colors, materials;
    Properties                      commands;
    bool                            commands_approved = false; // Session only. Never accept approval from a file.
    std::string                     material(unsigned id) const { return materials.count(id) ? materials.at(id) : filament; }
    bool                            same_slice(const Project& other, size_t index) const;
    void                            distribute(const Vec& bed, float gap, bool rotate);
    std::vector<Plate>              plates{{"Plate 1", {}, -1}};
    size_t                          active = 0;
    Plate&                          plate() { return plates.at(active); }
    const Plate&                    plate() const { return plates.at(active); }
};

class History
{
public:
    Project            project;
    size_t             generation() const { return changes; }
    const std::string& document_id() const { return document; }
    History            snapshot() const; // Current revision only, for worker inputs.
    void               commit(Project next);
    void               open(Project next, bool is_saved = true);
    void               undo();
    void               redo();
    bool               can_undo() const { return !past.empty(); }
    bool               can_redo() const { return !future.empty(); }
    bool               dirty() const { return saved != revision; }
    void               mark_saved() { saved = revision; }

private:
    size_t      changes  = 0;
    std::string document = session_id();
    struct Version
    {
        Project project;
        size_t  id;
    };
    std::vector<Version> past, future;
    size_t               revision = 0, saved = 0, serial = 0;
};

std::vector<Part> import_models(const fs::path& path);
Part              load_mesh(const fs::path& path);
Part              sample_part();
// Write scratch data in a private directory. Use export_stl for a file the user chose.
void write_stl(const fs::path& file, const Part& part, const std::atomic_bool* cancel = nullptr);
void export_stl(const fs::path& file, const Part& part, const std::atomic_bool* cancel = nullptr);
class Profiles;
std::string slot_color(const Project& p, unsigned slot);
enum class ProjectFormat { Native, Presets, Geometry };
void save_project(const fs::path& path,
                  const Project&  project,
                  ProjectFormat   format   = ProjectFormat::Native,
                  const Profiles* profiles = nullptr);
struct Document
{
    Project       project;
    ProjectFormat format = ProjectFormat::Geometry;
};
Document open_project(const fs::path& path, const Project& defaults, const Profiles* profiles = nullptr);
} // namespace SlicerKlein::App
