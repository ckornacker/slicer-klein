// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Geometry.hpp"

namespace SlicerKlein::App {
enum class Structure { Box, RoundBox, Cylinder, Hexagon, Slot, Cone, Tube, Tray, Tag, Sphere };
struct Dimensions
{
    Structure type  = Structure::Box;
    float     width = 20, length = 20, height = 20;
    float     radius = 3, wall = 2, hole = 5;
};
inline constexpr Dimensions KEY_TAG{Structure::Tag, 60, 18, 3};
Part                        make_structure(const Dimensions& dimensions);
bool                        has_flat_base(const Part& part);

enum class Side { Top, Front, Right, Back, Left, Bottom };
enum class Relief { Raise, Recess, Through };

// A right-handed frame viewed from outside. Coordinates and offsets are in
// millimetres, after applying the selected model's transform.
struct Workplane
{
    Vec origin = Vec::Zero(), right = Vec::UnitX(), up = Vec::UnitY();
    Vec normal() const { return right.cross(up); }
};
Workplane face_plane(const Part& base, Side side);
Workplane picked_plane(const Part& base, const BrushPoint& hit);
struct Placement
{
    Relief    operation = Relief::Raise;
    Workplane plane;
    float     horizontal = 0, vertical = 0, angle = 0;
    bool      fit = false;
};
// Optional spans distinguish new surfaces in a preview without altering the part's materials.
struct SurfaceRun
{
    size_t triangles;
    bool   from_tool;
};
Part              apply_tool(const Part& base, Part tool, const Placement& placement, std::vector<SurfaceRun>* surfaces = nullptr);
std::vector<Part> equal_sections(const Part& part, int axis, unsigned count);
} // namespace SlicerKlein::App
