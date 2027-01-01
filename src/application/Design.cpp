// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "Design.hpp"
#include "Solids.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <glib/gi18n.h>

namespace SlicerKlein::App {
namespace {
using Solid = manifold::Manifold;
using detail::model;
using detail::solid;
using detail::inherit;

Solid rounded(double w, double l, double h, double r)
{
    if (!(r > 0 && 2 * r <= std::min(w, l)))
        throw std::invalid_argument(_("Use a corner radius no larger than half the shorter side."));
    // The boundary also describes a capsule when the two end radii meet.
    manifold::SimplePolygon outline;
    for (int corner = 0; corner < 4; ++corner) {
        double x = corner == 0 || corner == 3 ? w - r : r;
        double y = corner < 2 ? l - r : r;
        for (int j = 0; j <= 24; ++j) {
            if ((w == 2 * r && (corner == 1 || corner == 3) && j == 0) ||
                (l == 2 * r && ((corner == 2 && j == 0) || (corner == 3 && j == 24))))
                continue;
            double a = (24 * corner + j) * M_PI / 48;
            outline.push_back({x + r * std::cos(a), y + r * std::sin(a)});
        }
    }
    return Solid::Extrude({outline}, h);
}

manifold::vec3 coords(const Vec& v) { return {v.x(), v.y(), v.z()}; }
} // namespace

Part sample_part() { return make_structure(KEY_TAG); }

Part make_structure(const Dimensions& d)
{
    const double w = d.width, l = d.length, h = d.height, t = d.wall;
    if (!(w > 0 && w <= 1000 && l > 0 && l <= 1000 && h > 0 && h <= 1000))
        throw std::invalid_argument(_("Enter dimensions between 0 and 1,000 mm."));
    switch (d.type) {
    case Structure::Box: return model(Solid::Cube({w, l, h}), _("Box"));
    case Structure::RoundBox: return model(rounded(w, l, h, d.radius), _("Rounded block"));
    case Structure::Cylinder: return primitive(Shape::Cylinder, w, h);
    case Structure::Sphere: return primitive(Shape::Sphere, w, h);
    case Structure::Cone: return primitive(Shape::Cone, w, h);
    case Structure::Tube:
        if (!(t > 0 && 2 * t < w))
            throw std::invalid_argument(_("The wall must be thinner than half the diameter."));
        return model(Solid::Cylinder(h, w / 2, -1, {96}) - Solid::Cylinder(h + 2, w / 2 - t, -1, {96}).Translate({0, 0, -1}), _("Tube"));
    case Structure::Hexagon: return model(Solid::Cylinder(h, w / std::sqrt(3.), -1, {6}), _("Hexagon"));
    case Structure::Slot: return model(rounded(w, l, h, std::min(w, l) / 2), _("Rounded slot"));
    case Structure::Tray:
        if (!(t > 0 && 2 * t < std::min(w, l) && t < h))
            throw std::invalid_argument(_("Reduce the wall thickness to leave room inside the tray."));
        return model(Solid::Cube({w, l, h}) - Solid::Cube({w - 2 * t, l - 2 * t, h}).Translate({t, t, t}), _("Open tray"));
    case Structure::Tag:
        if (!(d.hole > 0 && d.hole + 2 <= l && w > l))
            throw std::invalid_argument(_("Make the tag wider than its depth and leave at least 1 mm around the hole."));
        return model(rounded(w, l, h, l / 2) - Solid::Cylinder(h + 2, d.hole / 2, -1, {64}).Translate({l / 2, l / 2, -1}), _("Key tag"));
    }
    throw std::invalid_argument(_("Choose a shape."));
}

bool has_flat_base(const Part& part)
{
    // A bounding box can touch the print bed even when the object rests on a
    // single vertex or edge. Look for an actual triangle at the lowest Z.
    const auto& mesh  = *part.mesh;
    auto        t     = part.transform();
    float       limit = part.position.z() + .001f;
    for (size_t i = 0; i + 2 < mesh.size(); i += 3) {
        Vec a = t * mesh[i];
        if (a.z() > limit)
            continue;
        Vec b = t * mesh[i + 1], c = t * mesh[i + 2];
        if (b.z() <= limit && c.z() <= limit && std::abs((b - a).cross(c - a).z()) > 1.e-6f)
            return true;
    }
    return false;
}

Workplane face_plane(const Part& base, Side side)
{
    Vec  x = Vec::UnitX(), y = Vec::UnitY(), z = Vec::UnitZ();
    auto b     = base.bounds();
    auto plane = [&](Vec u, Vec v) -> Workplane { return {b.center() + .5f * b.sizes().cwiseProduct(u.cross(v)), u, v}; };
    switch (side) {
    case Side::Top: return plane(x, y);
    case Side::Front: return plane(x, z);
    case Side::Right: return plane(y, z);
    case Side::Back: return plane(-x, z);
    case Side::Left: return plane(-y, z);
    case Side::Bottom: return plane(x, -y);
    }
    throw std::invalid_argument(_("Choose a face."));
}

Workplane picked_plane(const Part& base, const BrushPoint& hit)
{
    const auto& m = *base.mesh;
    if (hit.face < 0 || size_t(hit.face) >= m.size() / 3 || !hit.hit.allFinite())
        throw std::invalid_argument(_("Choose a face."));
    size_t i = size_t(hit.face) * 3;
    Vec    n = (base.transform().linear() * ((m[i + 1] - m[i]).cross(m[i + 2] - m[i]))).normalized();
    if (!n.allFinite() || n.isZero())
        throw std::invalid_argument(_("Choose a flat face with a larger area."));
    Vec up    = std::abs(n.z()) > .9999f ? Vec(0, n.z() > 0 ? 1 : -1, 0) : Vec::UnitZ();
    Vec right = up.cross(n).normalized();
    return {hit.hit, right, n.cross(right)};
}

Part apply_tool(const Part& base, Part tool, const Placement& p, std::vector<SurfaceRun>* surfaces)
{
    const auto& frame = p.plane;
    Vec         n     = frame.normal();
    if (!frame.origin.allFinite() || !n.allFinite() || std::abs(n.norm() - 1) > .001f || !std::isfinite(p.horizontal) ||
        !std::isfinite(p.vertical) || !std::isfinite(p.angle))
        throw std::invalid_argument(_("Check the position and rotation."));
    Vec               origin = frame.origin + p.horizontal * frame.right + p.vertical * frame.up;
    Eigen::AngleAxisf spin(p.angle * float(M_PI / 180), n);
    Vec               x = spin * frame.right, y = spin * frame.up;
    tool.place(0, 0);
    Vec size = tool.bounds().sizes();
    if (!size.allFinite() || size.minCoeff() <= 0)
        throw std::invalid_argument(_("The tool needs a solid outline."));
    float scale = 1;
    auto  b     = base.bounds();
    if (p.fit) {
        // Shrink the text uniformly in its plane. Never scale the relief depth.
        Vec span = size.x() * x.cwiseAbs() + size.y() * y.cwiseAbs();
        for (int k = 0; k < 3; ++k) {
            if (span[k] <= .0001f)
                continue;
            float available = 2 * std::min(origin[k] - b.min()[k], b.max()[k] - origin[k]);
            scale           = std::min(scale, .9f * available / span[k]);
        }
        if (scale <= .0001f)
            throw std::invalid_argument(_("Move the text closer to the center of the face."));
    }
    // A small overlap prevents coincident faces. The requested height or
    // recess depth stays exact on the outside of a flat surface.
    float depth = size.z(), overlap = std::min(.05f, depth * .25f);
    if (p.operation == Relief::Through) {
        depth   = b.sizes().norm() + 1;
        overlap = depth;
    }
    // A pocket opens with the tool's bottom outline, including the wide end of a cone.
    Vec              direction = p.operation == Relief::Raise ? n : -n;
    manifold::mat3x4 transform(coords(scale * x), coords(scale * y), coords(direction * ((depth + overlap) / size.z())),
                               coords(origin - overlap * direction));
    auto             body    = solid(base);
    auto             cutter  = solid(tool).AsOriginal();
    auto             feature = cutter.Transform(transform);
    if ((body ^ feature).Volume() <= 1.e-7)
        throw std::runtime_error(_("The shape misses the model. Pick a flat face or move it closer to the center."));
    if (p.operation == Relief::Raise) {
        for (auto& piece : feature.Decompose())
            if (piece.Volume() > 0 && (body ^ piece).Volume() <= 1.e-7)
                throw std::runtime_error(_("Part of the design would float. Move it onto a flat surface or make it smaller."));
    }
    auto result = p.operation == Relief::Raise ? body + feature : body - feature;
    if (p.operation == Relief::Raise && result.Volume() <= body.Volume() + 1.e-7)
        throw std::runtime_error(_("The shape is inside the model. Pick a different face."));
    if (result.Status() != Solid::Error::NoError || result.IsEmpty())
        throw std::runtime_error(_("No solid remains. Check the dimensions and overlap."));
    auto data = result.GetMeshGL();
    if (surfaces) {
        surfaces->clear();
        const auto id = unsigned(cutter.OriginalID());
        for (size_t i = 0; i < data.runOriginalID.size(); ++i) {
            size_t count = (data.runIndex[i + 1] - data.runIndex[i]) / 3;
            if (count)
                surfaces->push_back({count, data.runOriginalID[i] == id});
        }
    }
    auto edited         = inherit(model(data, base.name, base.slot), base);
    edited.position.z() = base.position.z();
    return edited;
}

std::vector<Part> equal_sections(const Part& part, int axis, unsigned count)
{
    if (axis < 0 || axis > 2 || count < 2 || count > 12)
        throw std::invalid_argument(_("Choose 2 to 12 pieces."));
    auto           b         = part.bounds();
    auto           remaining = solid(part);
    manifold::vec3 normal(0.);
    normal[axis] = 1;
    std::vector<Part> pieces;
    for (unsigned i = 1; i <= count; ++i) {
        auto section = remaining;
        if (i < count) {
            auto split = remaining.SplitByPlane(normal, b.min()[axis] + double(b.sizes()[axis]) * i / count);
            remaining  = std::move(split.first);
            section    = std::move(split.second);
        }
        pieces.push_back(inherit(model(section, part.name + " " + std::to_string(i), part.slot), part));
    }
    return pieces;
}
} // namespace SlicerKlein::App
