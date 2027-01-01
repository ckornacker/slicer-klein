// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "Geometry.hpp"
#include "Solids.hpp"
#include <pango/pangocairo.h>
#include <algorithm>
#include <array>
#include <fstream>
#include <glib/gi18n.h>
#include <limits>
#include <set>
#include <stdexcept>
#include <nanosvg.h>

namespace SlicerKlein::App {
namespace {
using Solid = manifold::Manifold;
using Point = std::array<float, 3>;
Point point(Vec v) { return {v.x(), v.y(), v.z()}; }

} // namespace
using detail::solid;
using detail::model;
using detail::inherit;

static Solid solid_span(const Part& part, size_t start, size_t count, const std::set<float>& contacts = {})
{
    auto                      t = part.transform();
    manifold::MeshGL          m;
    std::map<Point, unsigned> index;
    for (size_t i = start; i < start + count; ++i) {
        const Vec& v     = part.mesh->at(i);
        auto [it, added] = index.emplace(point(v), index.size());
        if (added) {
            Vec p = t * v;
            // Rotations and translations in float can leave a submicron gap
            // between coplanar faces. Align only the temporary validation mesh.
            constexpr float tolerance = .0002f;
            auto            level     = contacts.lower_bound(p.z() - tolerance);
            if (level != contacts.end() && *level <= p.z() + tolerance)
                p.z() = *level;
            m.vertProperties.insert(m.vertProperties.end(), p.data(), p.data() + 3);
        }
        m.triVerts.push_back(it->second);
    }
    Solid obj(m);
    if (obj.Status() != Solid::Error::NoError)
        throw std::runtime_error(_("This operation needs a closed mesh. Check for open edges in Model Details."));
    return obj;
}

Solid detail::solid(const Part& part)
{
    if (!part.volumes.empty())
        throw std::runtime_error(_("Separate the assembly before editing its individual solids."));
    return solid_span(part, 0, part.mesh->size());
}

namespace {
Solid printable_solid(const Part& part, const std::set<float>& contacts)
{
    if (part.volumes.empty())
        return solid_span(part, 0, part.mesh->size(), contacts);
    part.check_volumes();
    auto   levels = contacts;
    auto   t      = part.transform();
    size_t offset = 0;
    for (auto& v : part.volumes) {
        if (v.role == Role::Solid) {
            float bottom = std::numeric_limits<float>::max();
            for (size_t i = offset; i < offset + v.triangles * 3; ++i)
                bottom = std::min(bottom, (t * part.mesh->at(i)).z());
            levels.insert(bottom);
        }
        offset += v.triangles * 3;
    }
    Solid  body, holes;
    size_t start = 0;
    for (auto& v : part.volumes) {
        if (v.role == Role::Solid)
            body += solid_span(part, start, v.triangles * 3, levels);
        else if (v.role == Role::Negative)
            holes += solid_span(part, start, v.triangles * 3, levels);
        start += v.triangles * 3;
    }
    return body - holes;
}

void check_grounded(const Solid& shape)
{
    if (shape.Status() != Solid::Error::NoError || shape.IsEmpty())
        throw std::runtime_error(_("No printable solid remains."));
    for (auto& piece : shape.Decompose())
        if (piece.Volume() > 0 && piece.BoundingBox().min.z > .001)
            throw std::runtime_error(_("A part is floating. Move it onto a flat surface or lower it to the bed."));
}

void check_overlap(const Solid& a, const Solid& b)
{
    if ((a ^ b).Volume() > 1.e-6)
        throw std::runtime_error(_("The models intersect. Change the position or use Combine Models to join them."));
}
} // namespace

void check_contact(const Part& base, const Part& upper)
{
    auto a = printable_solid(base, {upper.position.z()}), b = printable_solid(upper, {upper.position.z()});
    check_overlap(a, b);
    // Two surfaces disappear at a joint. A shared point or edge is not a footprint.
    auto joined = a + b;
    if (joined.Status() != Solid::Error::NoError || a.SurfaceArea() + b.SurfaceArea() - joined.SurfaceArea() < .0001)
        throw std::runtime_error(_("No flat contact with the base. Pick a flat top face or change the offsets."));
}

void check_assembly_support(const Part& part)
{
    if (!part.volumes.empty())
        check_grounded(printable_solid(part, {}));
}

std::vector<Part> print_stacks(const Plate& plate)
{
    std::vector<Part> output;
    for (auto& group : plate.placement_groups()) {
        if (group.size() == 1) {
            const auto& part = plate.parts[group.front()];
            if (part.printable && part.position.z() > 0)
                throw std::runtime_error(_("A model is floating. Use Drop to Bed or Place on Model in Transform."));
            output.push_back(part);
            continue;
        }
        std::stable_sort(group.begin(), group.end(),
                         [&](size_t i, size_t j) { return plate.parts[i].position.z() < plate.parts[j].position.z(); });
        std::vector<Part> parts;
        Solid             body;
        std::set<float>   contacts;
        for (auto i : group)
            contacts.insert(plate.parts[i].position.z());
        for (auto i : group) {
            auto& part = plate.parts[i];
            if (!part.ranges.empty() || !part.curve.empty())
                throw std::runtime_error(_("Remove height settings from the models before stacking them."));
            if (part.has_modifiers())
                throw std::runtime_error(_("Separate parts with modifiers before stacking them."));
            auto shape = printable_solid(part, contacts);
            if (!parts.empty())
                check_overlap(body, shape);
            body += shape;
            parts.push_back(part);
        }
        check_grounded(body);
        // Keep materials, paint and local overrides on their original triangle spans.
        auto stack = merged_mesh(parts);
        stack.name = parts.front().name;
        stack.overrides.clear();
        size_t start = 0;
        for (auto& part : parts) {
            if (part.volumes.empty())
                part.volumes.push_back({part.name, part.mesh->size() / 3});
            for (auto v : part.volumes) {
                if (!v.slot)
                    v.slot = part.slot;
                v.overrides.insert(part.overrides.begin(), part.overrides.end());
                stack.volumes.push_back(std::move(v));
            }
            for (auto& [face, paint] : part.facets)
                stack.facets[start + face] = paint;
            start += part.mesh->size() / 3;
        }
        stack.check_volumes();
        output.push_back(std::move(stack));
    }
    return output;
}

static Part from_mesh(std::string name, std::shared_ptr<Mesh> mesh, unsigned slot = 1)
{
    if (mesh->empty() || mesh->size() > 15000000)
        throw std::runtime_error(_("The result is empty or too large."));
    Bounds b;
    for (auto& v : *mesh) {
        if (!v.allFinite() || v.cwiseAbs().maxCoeff() > 1e7)
            throw std::runtime_error(_("Invalid geometry."));
        b.extend(v);
    }
    Part out{name, mesh};
    out.slot = slot;
    out.place(b.center().x(), b.center().y());
    return out;
}

Part detail::model(const Solid& s, std::string name, unsigned slot)
{
    if (s.Status() != Solid::Error::NoError || s.IsEmpty())
        throw std::runtime_error(_("No solid remains. Check the dimensions and overlap."));
    return model(s.GetMeshGL(), std::move(name), slot);
}

Part detail::model(const manifold::MeshGL& data, std::string name, unsigned slot)
{
    auto mesh = std::make_shared<Mesh>();
    mesh->reserve(data.triVerts.size());
    for (auto id : data.triVerts)
        mesh->emplace_back(data.vertProperties.data() + id * data.numProp);
    return from_mesh(name, mesh, slot);
}

namespace {
Part extrude(manifold::Polygons contours, float depth, const std::string& name)
{
    // Put the outermost contour first in counterclockwise winding. Holes retain the opposite order.
    double largest = 0;
    for (auto& path : contours) {
        double area = 0;
        for (size_t i = 0; i < path.size(); ++i) {
            auto a = path[i], b = path[(i + 1) % path.size()];
            area += a.x * b.y - b.x * a.y;
        }
        if (std::abs(area) > std::abs(largest))
            largest = area;
    }
    if (!largest)
        throw std::runtime_error(_("No closed outlines to extrude."));
    if (largest < 0)
        for (auto& path : contours)
            std::reverse(path.begin(), path.end());
    return model(Solid::Extrude(contours, depth), name);
}
} // namespace
Part primitive(Shape shape, float width, float height)
{
    if (!(width > 0 && height > 0))
        throw std::invalid_argument(_("Enter positive dimensions."));
    switch (shape) {
    case Shape::Box: return model(Solid::Cube({width, width, height}), _("Box"));
    case Shape::Cylinder: return model(Solid::Cylinder(height, width / 2, -1, {96}), _("Cylinder"));
    case Shape::Sphere: return model(Solid::Sphere(width / 2, {64}), _("Sphere"));
    case Shape::Cone: return model(Solid::Cylinder(height, width / 2, 0, {96}), _("Cone"));
    }
    throw std::invalid_argument(_("Unknown shape."));
}

Part lettering(const std::string& text, float height, float depth, LetterStyle style)
{
    if (text.empty() || text.size() > 256 || text.find_first_of("\r\n") != std::string::npos ||
        !g_utf8_validate(text.data(), text.size(), nullptr))
        throw std::invalid_argument(_("Enter a short line of text."));
    if (!(height > 0 && height <= 1000 && depth > 0 && depth <= 1000))
        throw std::invalid_argument(_("Enter positive dimensions."));
    const char* family  = style == LetterStyle::Serif   ? "Serif Bold" :
                          style == LetterStyle::Mono    ? "Monospace Bold" :
                          style == LetterStyle::Regular ? "Sans" :
                                                          "Sans Bold";
    auto        surface = cairo_image_surface_create(CAIRO_FORMAT_A8, 1, 1);
    auto        cr      = cairo_create(surface);
    cairo_surface_destroy(surface);
    auto layout = pango_cairo_create_layout(cr);
    auto font   = pango_font_description_from_string(family);
    pango_font_description_set_absolute_size(font, 100 * PANGO_SCALE);
    pango_layout_set_font_description(layout, font);
    pango_font_description_free(font);
    pango_layout_set_text(layout, text.c_str(), -1);
    pango_cairo_layout_path(cr, layout);
    g_object_unref(layout);
    auto path = cairo_copy_path_flat(cr);
    cairo_destroy(cr);
    manifold::Polygons loops;
    for (int i = 0; i < path->num_data; i += path->data[i].header.length) {
        auto p = &path->data[i];
        if (p->header.type == CAIRO_PATH_MOVE_TO)
            loops.emplace_back();
        if (p->header.type == CAIRO_PATH_MOVE_TO || p->header.type == CAIRO_PATH_LINE_TO)
            loops.back().push_back({p[1].point.x, -p[1].point.y});
    }
    cairo_path_destroy(path);
    loops.erase(std::remove_if(loops.begin(), loops.end(), [](auto& l) { return l.size() < 3; }), loops.end());
    Part  part   = extrude(loops, depth, text);
    float factor = height / part.bounds().sizes().y();
    return resize_model(part, {factor, factor, 1});
}

Part svg_model(const fs::path& file, float depth)
{
    if (fs::file_size(file) > 8 * 1024 * 1024)
        throw std::runtime_error("SVG exceeds 8 MiB.");
    std::unique_ptr<NSVGimage, decltype(&nsvgDelete)> image(nsvgParseFromFile(file.c_str(), "mm", 96), nsvgDelete);
    if (!image)
        throw std::runtime_error("Invalid SVG.");
    manifold::Polygons loops;
    for (auto shape = image->shapes; shape; shape = shape->next) {
        if (!(shape->flags & NSVG_FLAGS_VISIBLE) || shape->fill.type == NSVG_PAINT_NONE)
            continue;
        for (auto path = shape->paths; path; path = path->next) {
            if (path->npts < 4)
                continue;
            auto& loop = loops.emplace_back();
            for (int i = 0; i + 3 < path->npts; i += 3) {
                auto p = path->pts + 2 * i;
                for (int j = 0; j < 12; ++j) {
                    float t = j / 12.f, u = 1 - t;
                    auto cubic = [&](float* a) { return u * u * u * a[0] + 3 * u * u * t * a[2] + 3 * u * t * t * a[4] + t * t * t * a[6]; };
                    loop.push_back({cubic(p), -cubic(p + 1)});
                }
            }
        }
    }
    return extrude(std::move(loops), depth, display_name(file.filename()));
}

Part detail::inherit(Part out, const Part& original)
{
    out.printable = original.printable;
    out.overrides = original.overrides;
    out.ranges    = original.ranges;
    out.curve     = original.curve;
    return out;
}

void paint_surface(Part& p, const std::vector<BrushPoint>& points, unsigned mode, unsigned mark, float radius)
{
    auto  t     = p.transform();
    auto& m     = *p.mesh;
    auto  count = m.size() / 3;
    if (mark > 14 || mode > 5 || radius <= 0)
        throw std::runtime_error("Invalid brush.");
    unsigned channel = mark >= 7 ? 0 : (mark + 1) / 2, value = !mark ? 0 : mark >= 7 ? mark - 6 : 2 - mark % 2;
    auto     set = [&](size_t face) {
        if (!mark) {
            p.facets.erase(face);
            return;
        }
        p.facets[face][channel] = value;
    };
    for (auto& pt : points)
        if (pt.face < 0 || size_t(pt.face) >= count)
            throw std::runtime_error("Choose a face on the model.");
    if (mode == 0) {
        for (auto& pt : points)
            set(pt.face);
        return;
    }
    const auto normal = [&](size_t i) -> Vec { return (m[i + 1] - m[i]).cross(m[i + 2] - m[i]).normalized(); };
    if (mode >= 4) {
        if (count > 500000)
            throw std::runtime_error("Simplify this mesh before using connected fill.");
        // Match undirected edges. A shared vertex alone does not join surfaces.
        std::map<std::pair<Point, Point>, unsigned> edges;
        std::vector<std::vector<unsigned>>          adjacent(count);
        for (unsigned i = 0; i < count; i++)
            for (unsigned j = 0; j < 3; j++) {
                auto a = point(m[3 * i + j]), b = point(m[3 * i + (j + 1) % 3]);
                if (a > b)
                    std::swap(a, b);
                auto [it, added] = edges.emplace(std::make_pair(a, b), i);
                if (!added) {
                    adjacent[i].push_back(it->second);
                    adjacent[it->second].push_back(i);
                }
            }
        auto current = [&](unsigned i) {
            auto it = p.facets.find(i);
            return it == p.facets.end() ? 0 : int(it->second[channel]);
        };
        std::vector<bool> visited(count);
        for (auto& seed : points) {
            if (visited[seed.face])
                continue;
            int                   original = current(seed.face);
            std::vector<unsigned> region{unsigned(seed.face)};
            visited[seed.face] = true;
            bool   enclosed    = true;
            Bounds size;
            for (size_t n = 0; n < region.size(); n++) {
                unsigned face = region[n];
                for (int j = 0; j < 3; ++j)
                    size.extend(t * m[3 * face + j]);
                if (adjacent[face].size() != 3)
                    enclosed = false;
                for (auto other : adjacent[face]) {
                    if (current(other) != original) {
                        if (current(other) != int(value))
                            enclosed = false;
                    } else if (!visited[other]) {
                        visited[other] = true;
                        region.push_back(other);
                    }
                }
            }
            if (mode == 5 && (!enclosed || region.size() == count || size.sizes().maxCoeff() > 2 * radius))
                continue;
            for (auto face : region)
                set(face);
        }
        return;
    }
    std::vector<Vec> normals;
    for (auto& pt : points) {
        set(pt.face);
        normals.push_back(normal(pt.face * 3));
    }
    for (size_t j = 0; j < m.size(); j += 3) {
        Vec center = t * ((m[j] + m[j + 1] + m[j + 2]) / 3.f);
        Vec n      = normal(j);
        for (size_t i = 0; i < points.size(); ++i) {
            auto& base  = normals[i];
            Vec   delta = center - points[i].hit;
            if (mode == 1 && (delta.squaredNorm() > radius * radius || base.dot(n) < 0))
                continue;
            if (mode == 2 && (n.dot(base) < .9999f || std::abs((t.linear() * base).normalized().dot(delta)) > .01f))
                continue;
            if (mode == 3 && std::abs(delta.z()) > radius)
                continue;
            set(j / 3);
            break;
        }
    }
}

Part refine_mesh(const Part& source, unsigned levels)
{
    if (!levels || levels > 6)
        throw std::runtime_error("Select one to six subdivision steps.");
    Part part = source;
    part.source.clear();
    // Subdivide both sides of each shared edge to avoid cracks. A child inherits
    // all four marks and remains in the same contiguous assembly volume.
    while (levels--) {
        if (part.mesh->size() > 1500000 / 4)
            throw std::runtime_error("Choose fewer steps to stay below 500,000 triangles.");
        auto mesh = std::make_shared<Mesh>();
        mesh->reserve(part.mesh->size() * 4);
        auto& m = *part.mesh;
        for (size_t i = 0; i < m.size(); i += 3) {
            const auto &a = m[i], &b = m[i + 1], &c = m[i + 2];
            Vec         ab = (a + b) * .5f, bc = (b + c) * .5f, ca = (c + a) * .5f;
            mesh->insert(mesh->end(), {a, ab, ca, ab, b, bc, ca, bc, c, ab, bc, ca});
        }
        auto marks = std::move(part.facets);
        part.facets.clear();
        for (auto& [face, paint] : marks)
            for (unsigned child = 0; child < 4; ++child)
                part.facets[4 * face + child] = paint;
        for (auto& volume : part.volumes)
            volume.triangles *= 4;
        part.mesh = mesh;
    }
    part.check_volumes();
    return part;
}

Part clean_mesh(const Part& source)
{
    if (!source.volumes.empty())
        throw std::runtime_error("Separate parts before cleaning a mesh.");
    auto& m    = *source.mesh;
    auto  mesh = std::make_shared<Mesh>();
    Part  part = source;
    part.facets.clear();
    part.source.clear();
    std::set<std::array<Point, 3>> seen;
    auto                           t = source.transform();
    for (size_t i = 0; i < m.size(); i += 3) {
        Vec a = t * m[i], b = t * m[i + 1], c = t * m[i + 2];
        if ((b - a).cross(c - a).norm() < 2.e-10f)
            continue;
        std::array<Point, 3> face{point(m[i]), point(m[i + 1]), point(m[i + 2])};
        std::sort(face.begin(), face.end());
        if (!seen.insert(face).second)
            continue;
        if (auto it = source.facets.find(i / 3); it != source.facets.end())
            part.facets[mesh->size() / 3] = it->second;
        mesh->insert(mesh->end(), m.begin() + i, m.begin() + i + 3);
    }
    if (mesh->empty())
        throw std::runtime_error("No usable faces remain.");
    part.mesh = mesh;
    return part;
}

Part assemble(const std::vector<Part>& parts)
{
    auto  out     = merged_mesh(parts);
    auto& first   = parts.front();
    out.name      = first.name;
    out.printable = first.printable;
    out.ranges    = first.ranges;
    out.curve     = first.curve;
    size_t start  = 0;
    for (auto& p : parts) {
        if (!p.volumes.empty())
            throw std::runtime_error("Separate existing assemblies first.");
        if (p.printable != out.printable)
            throw std::runtime_error("Choose models with the same print status.");
        if (&p != &first && (!p.ranges.empty() || !p.curve.empty()))
            throw std::runtime_error("Only the primary model can have height settings.");
        out.volumes.push_back({p.name, p.mesh->size() / 3, Role::Solid, p.slot == first.slot ? 0 : p.slot, p.overrides});
        for (auto& [face, s] : p.facets)
            out.facets[start + face] = s;
        start += p.mesh->size() / 3;
    }
    out.check_volumes();
    return out;
}
std::vector<Part> separate(const Part& p)
{
    p.check_volumes();
    if (p.volumes.empty())
        throw std::runtime_error("Select an assembly.");
    auto              transform = p.transform();
    std::vector<Part> result;
    size_t            begin = 0;
    for (auto& v : p.volumes) {
        auto   mesh = std::make_shared<Mesh>();
        size_t end  = begin + v.triangles;
        for (size_t i = 3 * begin; i < 3 * end; ++i)
            mesh->push_back(transform * p.mesh->at(i));
        auto part = inherit(from_mesh(v.name, mesh, v.slot ? v.slot : p.slot), p);
        for (auto& [key, value] : v.overrides)
            part.overrides[key] = value;
        for (auto it = p.facets.lower_bound(begin); it != p.facets.end() && it->first < end; ++it)
            part.facets[it->first - begin] = it->second;
        part.printable = p.printable && v.role == Role::Solid;
        result.push_back(std::move(part));
        begin = end;
    }
    return result;
}
void translate_volume(Part& p, size_t index, Vec offset)
{
    p.check_volumes();
    auto& volume = p.volumes.at(index);
    if (!offset.allFinite())
        throw std::runtime_error("Invalid part offset.");
    auto   t     = p.transform();
    auto   mesh  = std::make_shared<Mesh>(*p.mesh);
    size_t begin = 0;
    for (size_t i = 0; i < index; ++i)
        begin += 3 * p.volumes[i].triangles;
    Bounds bounds;
    for (size_t i = 0; i < mesh->size(); ++i) {
        Vec point = t * mesh->at(i);
        if (i >= begin && i < begin + volume.triangles * 3)
            point += offset;
        mesh->at(i) = point;
        bounds.extend(point);
    }
    p.mesh  = mesh;
    p.scale = 1;
    p.rotation.setZero();
    p.position.head<2>() = bounds.center().head<2>();
}
Part merged_mesh(const std::vector<Part>& parts)
{
    auto mesh = std::make_shared<Mesh>();
    for (auto& part : parts) {
        if (mesh->size() + part.mesh->size() > 15000000)
            throw std::runtime_error(_("Combined mesh is too large."));
        auto t = part.transform();
        for (auto& v : *part.mesh)
            mesh->push_back(t * v);
    }
    auto part = inherit(from_mesh(_("Combined"), mesh, parts.at(0).slot), parts.at(0));
    return part;
}
Part combine(const std::vector<Part>& parts, Boolean op)
{
    Solid out = solid(parts.at(0));
    for (size_t i = 1; i < parts.size(); i++) {
        auto other = solid(parts[i]);
        if (op == Boolean::Subtract && (out ^ other).Volume() <= 1.e-7)
            throw std::runtime_error(_("A cutter misses the base. Center it or change the offsets."));
        out = op == Boolean::Union ? out + other : op == Boolean::Subtract ? out - other : out ^ other;
    }
    if (op == Boolean::Union) {
        auto shells = out.Decompose();
        if (std::count_if(shells.begin(), shells.end(), [](const Solid& s) { return s.Volume() > 0; }) > 1)
            throw std::runtime_error(_("The solids do not join. Move them together or choose Group as one mesh."));
    }
    return inherit(model(out, parts.front().name, parts.front().slot), parts.front());
}
std::vector<Part> cut(const Part& part, int axis, float offset, float pin)
{
    auto b = part.bounds();
    if (axis < 0 || axis > 2 || !(offset > 0 && offset < b.sizes()[axis]) || !std::isfinite(pin) || pin < 0)
        throw std::runtime_error(_("The cut must pass through the model."));
    manifold::vec3 direction(0.0);
    direction[axis]     = 1;
    auto [above, below] = solid(part).SplitByPlane(direction, b.min()[axis] + offset);
    if (pin > 0) {
        if (axis != 2)
            throw std::runtime_error(_("Use a horizontal cut to add a connector."));
        auto c        = b.center();
        auto cylinder = [&](double radius, double start, double end) {
            return Solid::Cylinder(end - start, radius, -1, {48}).Translate({c.x(), c.y(), b.min().z() + offset + start});
        };
        // Check the entire joint, including a 0.4 mm wall around the blind socket.
        if ((cylinder(pin / 2, -.2, 0) - below).Volume() > 1.e-6 || (cylinder(pin / 2 + .55, 0, pin + .8) - above).Volume() > 1.e-6)
            throw std::runtime_error(_("The center of the cut needs more solid material for this pin."));
        below = below + cylinder(pin / 2, -.2, pin + .2);
        above = above - cylinder(pin / 2 + .15, -.2, pin + .4);
    }
    return {inherit(model(below, part.name + " A", part.slot), part), inherit(model(above, part.name + " B", part.slot), part)};
}
std::vector<Part> split_shells(const Part& part)
{
    std::vector<Part> result;
    for (auto& item : solid(part).Decompose()) {
        if (item.Volume() <= 0)
            throw std::runtime_error("This model contains internal cavities.");
        result.push_back(inherit(model(item, part.name + " " + std::to_string(result.size() + 1), part.slot), part));
    }
    if (result.size() < 2)
        throw std::runtime_error("This model is already a single piece.");
    return result;
}
Part simplify(const Part& p, float tolerance)
{
    auto out         = model(solid(p).Simplify(tolerance), p.name, p.slot);
    out.position.z() = p.position.z();
    return inherit(std::move(out), p);
}
Part resize_model(const Part& p, Vec factors)
{
    if (!factors.allFinite() || factors.cwiseAbs().minCoeff() < 1e-7f)
        throw std::runtime_error("Choose nonzero dimensions.");
    auto t    = p.transform();
    auto mesh = std::make_shared<Mesh>();
    for (auto& v : *p.mesh)
        mesh->push_back((t * v - p.position).cwiseProduct(factors));
    if (factors.prod() < 0)
        for (size_t i = 0; i < mesh->size(); i += 3)
            std::swap((*mesh)[i], (*mesh)[i + 1]);
    Part out = p;
    out.source.clear();
    out.rotation.setZero();
    out.scale = 1;
    out.mesh  = mesh;
    return out;
}
Part orient(const Part& part, int triangle)
{
    auto& m    = *part.mesh;
    auto  t    = part.transform();
    Vec   face = Vec::Zero();
    // Rank candidate orientations by total surface area with a common normal.
    std::map<std::array<int, 3>, float> faces;
    std::map<std::array<int, 3>, Vec>   normals;
    for (size_t i = 0; i < m.size(); i += 3) {
        if (triangle >= 0 && int(i / 3) != triangle)
            continue;
        Vec n = (t.linear() * (m[i + 1] - m[i])).cross(t.linear() * (m[i + 2] - m[i]));
        if (n.isZero())
            continue;
        if (triangle >= 0) {
            face = n.normalized();
            break;
        }
        auto               key = (n.normalized() * 1000).array().round().cast<int>().eval();
        std::array<int, 3> dir{key[0], key[1], key[2]};
        faces[dir] += n.norm();
        normals[dir] = n.normalized();
    }
    if (triangle < 0 && !faces.empty())
        face = normals.at(std::max_element(faces.begin(), faces.end(), [](auto& a, auto& b) { return a.second < b.second; })->first);
    if (face.isZero())
        throw std::runtime_error("No usable surface found.");
    Eigen::Matrix3f r    = Eigen::Quaternionf::FromTwoVectors(face, -Vec::UnitZ()).toRotationMatrix();
    auto            mesh = std::make_shared<Mesh>();
    for (auto& v : m)
        mesh->push_back(r * t.linear() * v);
    Part out = part;
    out.source.clear();
    out.mesh = mesh;
    out.rotation.setZero();
    out.scale = 1;
    return out;
}
std::vector<std::pair<double, double>> adaptive_layers(const Part& part, double fine, double coarse, unsigned smoothing)
{
    if (!(fine > 0 && coarse >= fine && smoothing <= 10))
        throw std::runtime_error("Choose a valid layer height interval.");
    auto   matrix = part.transform();
    double height = part.bounds().sizes().z();
    if (height < coarse)
        throw std::runtime_error("The part is too thin for variable layers.");
    const int           steps = std::clamp(int(std::min(512., height / coarse)), 2, 512);
    std::vector<double> profile(steps + 1, coarse);
    auto&               m = *part.mesh;
    // Shallow slopes show more stair stepping. Limit thickness wherever such a face crosses a band.
    for (size_t i = 0; i < m.size(); i += 3) {
        Vec    a = matrix * m[i], b = matrix * m[i + 1], c = matrix * m[i + 2];
        double slope = std::abs((b - a).cross(c - a).normalized().z());
        if (slope < .01 || slope > .99999)
            continue;
        int    first = std::clamp(int(std::min({a.z(), b.z(), c.z()}) * steps / height), 0, steps);
        int    last  = std::clamp(int(std::ceil(std::max({a.z(), b.z(), c.z()}) * steps / height)), 0, steps);
        double h     = coarse - (coarse - fine) * slope;
        for (int j = first; j <= last; ++j)
            profile[j] = std::min(profile[j], h);
    }
    for (unsigned n = 0; n < smoothing; n++) {
        auto prev = profile;
        for (int j = 1; j < steps; ++j)
            profile[j] = (prev[j - 1] + 2 * prev[j] + prev[j + 1]) * .25;
    }
    std::vector<std::pair<double, double>> curve;
    for (int j = 0; j <= steps; ++j)
        curve.emplace_back(double(j) / steps, profile[j]);
    return curve;
}
MeshReport analyze(const Part& p)
{
    MeshReport                                  result;
    std::map<std::pair<Point, Point>, unsigned> edges;
    auto                                        t = p.transform();
    auto&                                       m = *p.mesh;
    for (size_t i = 0; i < m.size(); i += 3) {
        Vec    a = t * m[i], b = t * m[i + 1], c = t * m[i + 2];
        double area = (b - a).cross(c - a).norm() / 2.;
        result.area += area;
        result.degenerate += area < 1e-10;
        result.volume += a.cast<double>().dot(b.cast<double>().cross(c.cast<double>())) / 6.;
        for (int j = 0; j < 3; j++) {
            auto u = point(m[i + j]), v = point(m[i + (j + 1) % 3]);
            if (u > v)
                std::swap(u, v);
            ++edges[{u, v}];
        }
    }
    for (auto& [edge, n] : edges) {
        result.open_edges += n == 1;
        result.nonmanifold += n > 2;
    }
    result.volume = std::abs(result.volume);
    return result;
}
} // namespace SlicerKlein::App
