// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Workspace.hpp"
namespace SlicerKlein::App {
enum class Shape { Box, Cylinder, Sphere, Cone };
enum class LetterStyle { Bold, Regular, Serif, Mono };
enum class Boolean { Union, Subtract, Intersect };
Part primitive(Shape shape, float width, float height);
Part lettering(const std::string& text, float height, float depth, LetterStyle style = LetterStyle::Bold);
Part svg_model(const fs::path& file, float depth = 2);
Part combine(const std::vector<Part>& parts, Boolean op);
void paint_surface(Part& p, const std::vector<BrushPoint>& points, unsigned mode, unsigned mark, float radius);
Part refine_mesh(const Part& p, unsigned levels);
Part clean_mesh(const Part& p);
Part assemble(const std::vector<Part>& parts);
// The engine seats individual objects on the bed. Only its 3MF gets grouped stacks.
std::vector<Part> print_stacks(const Plate& plate);
void              check_contact(const Part& base, const Part& upper);
void              check_assembly_support(const Part& part);
std::vector<Part> separate(const Part& part);
void              translate_volume(Part& part, size_t index, Vec offset);
Part              merged_mesh(const std::vector<Part>& parts);
std::vector<Part> cut(const Part& part, int axis, float offset, float pin = 0);
std::vector<Part> split_shells(const Part& part);
Part              simplify(const Part& part, float tolerance);
Part              resize_model(const Part& part, Vec factors);
Part              orient(const Part& part, int triangle = -1);
struct MeshReport
{
    size_t open_edges = 0, nonmanifold = 0, degenerate = 0;
    double area = 0, volume = 0;
};
std::vector<std::pair<double, double>> adaptive_layers(const Part& part, double fine, double coarse, unsigned smoothing);
MeshReport                             analyze(const Part& part);
} // namespace SlicerKlein::App
