// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "Automation.hpp"
#include <cairo.h>
#include <glib.h>

namespace SlicerKlein::App::Automation {
namespace {
using Point   = Eigen::Vector3d;
using Surface = std::unique_ptr<cairo_surface_t, decltype(&cairo_surface_destroy)>;
using Context = std::unique_ptr<cairo_t, decltype(&cairo_destroy)>;
unsigned rgb(const std::string& value) { return std::stoul(value.substr(1), nullptr, 16); }
unsigned shade(unsigned base, double intensity)
{
    unsigned color = 0;
    for (int shift : {0, 8, 16})
        color |= unsigned(std::clamp(((base >> shift) & 255) * intensity, 0., 255.)) << shift;
    return color;
}
void color(cairo_t* c, unsigned value) { cairo_set_source_rgb(c, (value >> 16) / 255., ((value >> 8) & 255) / 255., (value & 255) / 255.); }
std::string png(cairo_surface_t* surface)
{
    std::string bytes;
    auto        write = [](void* data, const unsigned char* chunk, unsigned count) {
        try {
            static_cast<std::string*>(data)->append(reinterpret_cast<const char*>(chunk), count);
            return CAIRO_STATUS_SUCCESS;
        } catch (...) {
            return CAIRO_STATUS_WRITE_ERROR;
        }
    };
    require(cairo_surface_write_to_png_stream(surface, write, &bytes) == CAIRO_STATUS_SUCCESS, "PNG encoding failed.");
    g_autofree char* data = g_base64_encode(reinterpret_cast<const guchar*>(bytes.data()), bytes.size());
    return data;
}

// Orthographic z-buffer. Sample centers use the same top-left convention as pick().
void triangle(uint32_t* pixels, std::vector<float>& depths, int w, int h, Point a, Point b, Point c, unsigned tint, size_t& budget)
{
    auto   low = a.cwiseMin(b).cwiseMin(c).eval(), high = a.cwiseMax(b).cwiseMax(c).eval();
    int    x0 = int(std::clamp(std::floor(low.x()), 0., double(w))), x1 = int(std::clamp(std::ceil(high.x()), 0., double(w)));
    int    y0 = int(std::clamp(std::floor(low.y()), 0., double(h))), y1 = int(std::clamp(std::ceil(high.y()), 0., double(h)));
    Point  u = b - a, v = c - a;
    double det = u.x() * v.y() - u.y() * v.x();
    if (std::abs(det) < 1e-10)
        return;
    size_t work = size_t(x1 - x0) * (y1 - y0);
    require(work <= budget, "Render too complex. Isolate a model or reduce image size.");
    budget -= work;
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x) {
            double dx = x + .5 - a.x(), dy = y + .5 - a.y();
            double s = (dx * v.y() - dy * v.x()) / det, t = (dy * u.x() - dx * u.y()) / det;
            if (s < -1e-9 || t < -1e-9 || s + t > 1.000000001)
                continue;
            size_t pos = y * w + x;
            double z   = a.z() + s * u.z() + t * v.z();
            if (z > depths[pos]) {
                depths[pos] = z;
                pixels[pos] = tint;
            }
        }
}
double scalar(const Path& path, const std::string& by)
{
    if (by == "speed")
        return path.speed;
    if (by == "flow")
        return path.flow();
    if (by == "width")
        return path.width;
    if (by == "height")
        return path.height;
    if (by == "seconds")
        return path.speed > 0 ? (path.end - path.start).norm() / path.speed : 0;
    return by == "temperature" ? path.temperature : path.fan;
}
} // namespace
Json Frame::render(const Json& a, const Project& p, const Vec& bed, const Result* r, const std::atomic_bool& stop)
{
    auto& pl  = p.plates.at(plate);
    width     = a.value("width_px", 800);
    height    = a.value("height_px", 600);
    auto view = a.value("view", r ? "top" : "home");
    if (view == "top" || view == "bottom") {
        normal = {0, 0, view == "top" ? 1. : -1.};
        right  = Point::UnitX();
    } else {
        double yaw = (view == "front" ? 0. :
                      view == "right" ? 90. :
                      view == "left"  ? -90. :
                      view == "back"  ? 180. :
                                        a.value("yaw_deg", -45.)) *
                     M_PI / 180;
        double pitch = (view == "home" || view == "orbit" ? a.value("pitch_deg", 45.) : 0.) * M_PI / 180;
        normal       = {sin(yaw) * cos(pitch), -cos(yaw) * cos(pitch), sin(pitch)};
        right        = {cos(yaw), sin(yaw), 0};
    }
    up             = normal.cross(right);
    Json   visible = Json::array();
    Bounds bounds;
    if (r)
        bounds = r->extent;
    else {
        if (a.contains("target"))
            only = find_part(pl, a.at("target"));
        for (size_t i = 0; i < pl.parts.size(); ++i)
            if (only < 0 || int(i) == only) {
                bounds.extend(pl.parts[i].bounds());
                visible.push_back(pl.parts[i].id);
            }
    }
    if (bounds.isEmpty() || a.value("fit_bed", false)) {
        bounds.extend(Vec::Zero());
        bounds.extend(Vec(bed.x(), bed.y(), 0));
    }
    require(bounds.min().allFinite() && bounds.max().allFinite(), "Invalid scene extent.");
    center     = a.contains("center_mm") ? vector3(a.at("center_mm")).cast<double>().eval() : bounds.center().cast<double>().eval();
    Point size = bounds.sizes().cast<double>();
    distance   = 10. + size.norm() + (center - bounds.center().cast<double>()).norm();
    scale      = .88 * std::min(width / std::max(.01, right.cwiseAbs().dot(size)), height / std::max(.01, up.cwiseAbs().dot(size))) *
            a.value("zoom", 1.);
    require(scale > 0 && std::isfinite(scale), "Invalid scene scale.");
    id                 = session_id();
    Json          info = {{"frame_id", id},
                          {"width_px", width},
                          {"height_px", height},
                          {"projection", "orthographic"},
                          {"view", view},
                          {"center_mm", xyz(center.cast<float>())},
                          {"right", xyz(right.cast<float>())},
                          {"up", xyz(up.cast<float>())},
                          {"toward_camera", xyz(normal.cast<float>())},
                          {"px_per_mm", scale},
                          {"visible_objects", visible},
                          {"pickable", !r}};
    constexpr int ss   = 2;
    int           w = width * ss, h = height * ss;
    Surface       canvas(cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h), cairo_surface_destroy);
    Context       cr(cairo_create(canvas.get()), cairo_destroy);
    auto          c = cr.get();
    color(c, 0xf4f6fa);
    cairo_paint(c);
    auto project = [&](Point point) -> Point {
        point -= center;
        return {w * .5 + right.dot(point) * scale * ss, h * .5 - up.dot(point) * scale * ss, normal.dot(point)};
    };
    auto line = [&](Vec start, Vec end, double thickness, unsigned tint) {
        auto from = project(start.cast<double>()), to = project(end.cast<double>());
        color(c, tint);
        cairo_set_line_width(c, thickness);
        cairo_move_to(c, from.x(), from.y());
        cairo_line_to(c, to.x(), to.y());
        cairo_stroke(c);
    };
    cairo_set_line_cap(c, CAIRO_LINE_CAP_ROUND);
    if (a.value("fit_bed", false) || (!r && only < 0)) {
        for (int x = 0; x <= bed.x(); x += 10)
            line({float(x), 0, 0}, {float(x), bed.y(), 0}, x % 50 ? 1 : 2, 0xd7dfea);
        for (int y = 0; y <= bed.y(); y += 10)
            line({0, float(y), 0}, {bed.x(), float(y), 0}, y % 50 ? 1 : 2, 0xd7dfea);
    }
    if (!r) {
        cairo_surface_flush(canvas.get());
        require(cairo_surface_status(canvas.get()) == CAIRO_STATUS_SUCCESS, "Cannot allocate frame.");
        auto               pixels = reinterpret_cast<uint32_t*>(cairo_image_surface_get_data(canvas.get()));
        std::vector<float> depths(w * h, -std::numeric_limits<float>::infinity());
        Point              light  = (normal + up * .58 - right * .45).normalized();
        size_t             budget = 400000000;
        for (size_t j = 0; j < pl.parts.size(); ++j) {
            if (only >= 0 && int(j) != only)
                continue;
            auto&    part   = pl.parts[j];
            auto     t      = part.transform().cast<double>();
            auto&    mesh   = *part.mesh;
            size_t   volume = 0, boundary = 0;
            unsigned base = part.slot;
            Role     role = Role::Solid;
            for (size_t i = 0; i < mesh.size(); i += 3) {
                if (i % 3072 == 0)
                    require(!stop, "Cancelled");
                if (i / 3 == boundary && volume < part.volumes.size()) {
                    auto& v = part.volumes[volume++];
                    boundary += v.triangles;
                    base = v.slot ? v.slot : part.slot;
                    role = v.role;
                }
                unsigned tint = rgb(slot_color(p, base));
                if (role != Role::Solid)
                    tint = role == Role::Negative ? 0x8353bd : 0x268e98;
                if (auto paint = part.facets.find(i / 3); paint != part.facets.end()) {
                    auto s = paint->second;
                    if (s[0])
                        tint = rgb(slot_color(p, s[0]));
                    if (s[1])
                        tint = s[1] == 1 ? 0x189f67 : 0xc33344;
                    if (s[2])
                        tint = s[2] == 1 ? 0x2246bb : 0x921759;
                    if (s[3])
                        tint = s[3] == 1 ? 0xe2cd1b : 0x783622;
                }
                if (!part.printable)
                    tint = 0x9ca8b7;
                Point u = t * mesh[i].cast<double>(), v = t * mesh[i + 1].cast<double>(), z = t * mesh[i + 2].cast<double>();
                auto  n         = (v - u).cross(z - u).normalized();
                auto  intensity = .46 + .64 * std::max(0., light.dot(n)) + .08 * std::max(0., normal.dot(n));
                triangle(pixels, depths, w, h, project(u), project(v), project(z), shade(tint, intensity), budget);
            }
        }
        // Darken the recessed side of a depth discontinuity. A straight
        // top view would otherwise hide embossing on a same-color face.
        for (int y = 2; y < h - 2; ++y) {
            if (y % 128 == 0)
                require(!stop, "Cancelled");
            for (int x = 2; x < w - 2; ++x) {
                int pos = y * w + x;
                if (!std::isfinite(depths[pos]))
                    continue;
                double occlusion = 0;
                for (int offset : {-2, 2, -2 * w, 2 * w, -w - 1, w + 1, -w + 1, w - 1}) {
                    auto rise = (depths[pos + offset] - depths[pos]) * scale * ss;
                    occlusion += std::clamp((rise - 1.6) / 3., 0., 1.);
                }
                if (occlusion > 0)
                    pixels[pos] = shade(pixels[pos], 1. - std::min(.55, occlusion * .135));
            }
        }
        cairo_surface_mark_dirty(canvas.get());
        info["legend"] = "Slot colors shaded by face. Gray disabled, violet negative, teal modifier. Paint overrides slot colors.";
    } else {
        auto first = a.value("layer", 1u), last = a.value("end_layer", first);
        require(first <= last && last <= r->layers.size(), "Layer interval outside slice.");
        size_t start = first == 1 ? 0 : r->layers[first - 2].end, end = r->layers[last - 1].end;
        require(end - start <= 1500000, "Reduce the layer interval for rendering.");
        auto by    = a.value("color_by", "feature");
        auto match = [&](const Path& path) {
            return (!a.contains("slot") || a.at("slot") == path.slot) &&
                   (!a.contains("feature") || a.at("feature") == features.at(size_t(path.feature)));
        };
        double maximum = 0;
        if (by != "slot" && by != "feature")
            for (size_t i = start; i < end; ++i)
                if (match(r->paths[i]))
                    maximum = std::max(maximum, scalar(r->paths[i], by));
        static const std::string palette[] = {"#164d78", "#df7621", "#1c9a7b", "#9052ae", "#66738a"};
        for (size_t i = start; i < end; ++i) {
            if (i % 1024 == 0)
                require(!stop, "Cancelled");
            auto& path = r->paths[i];
            if (!match(path))
                continue;
            unsigned tint = rgb(palette[int(path.feature)]);
            if (by == "slot")
                tint = rgb(slot_color(p, std::clamp(path.slot, 1u, 8u)));
            else if (by != "feature") {
                double f = std::clamp(scalar(path, by) / std::max(maximum, 1e-9), 0., 1.);
                tint     = (unsigned(20 + 210 * f) << 16) + 0x5700 + unsigned(215 - 186 * f);
            }
            line(path.start, path.end, std::max(1., path.width * scale * ss * .9), tint);
        }
        if (a.contains("events"))
            for (auto& event : r->events) {
                if (event.layer < first || event.layer > last)
                    continue;
                auto& types = a.at("events");
                if (std::find(types.begin(), types.end(), markers.at(int(event.type))) != types.end())
                    line(event.from, event.to, event.type == Event::Travel ? 2 : 9, 0xc62052);
            }
        info["layer"]     = first;
        info["end_layer"] = last;
        info["color_by"]  = by;
        if (by == "feature")
            for (size_t i = 0; i < features.size(); ++i)
                info["legend"][features[i]] = palette[i];
        else if (by != "slot")
            info["legend"] = {{"blue", 0}, {"red", maximum}};
    }
    require(cairo_status(c) == CAIRO_STATUS_SUCCESS, "Drawing failed.");
    Surface final(cairo_image_surface_create(CAIRO_FORMAT_RGB24, width, height), cairo_surface_destroy);
    Context down(cairo_create(final.get()), cairo_destroy);
    cairo_scale(down.get(), 1. / ss, 1. / ss);
    cairo_set_source_surface(down.get(), canvas.get(), 0, 0);
    cairo_paint(down.get());
    if (!r || a.value("color_by", "feature") == "slot")
        for (unsigned slot = 1; slot <= 8; slot++)
            info["slot_colors"][std::to_string(slot)] = slot_color(p, slot);
    info["png"] = png(final.get());
    return info;
}
Json Frame::pick(const Json& a, const Project& p) const
{
    auto& pl    = p.plates.at(plate);
    auto  query = [&](int x, int y, Json& out) {
        require(x >= 0 && x < width && y >= 0 && y < height, "Pixel outside frame.");
        Point start = center + normal * distance + (right * (x + .5 - width * .5) - up * (y + .5 - height * .5)) / scale;
        int   facet;
        Vec   point;
        int   index = intersect_plate(pl, start, -normal * (2 * distance), &facet, &point, only);
        require(index >= 0, "No surface at this pixel.");
        auto&  part   = pl.parts.at(index);
        auto   plane  = picked_plane(part, {facet, point});
        size_t volume = 0, limit = 0;
        for (auto& item : part.volumes) {
            limit += item.triangles;
            if (size_t(facet) < limit)
                break;
            ++volume;
        }
        out = {{"target", part.id},
               {"facet", facet},
               {"volume", volume},
               {"point_mm", xyz(point)},
               {"normal", xyz(plane.normal())},
               {"right", xyz(plane.right)},
               {"up", xyz(plane.up)}};
        return point;
    };
    Json info;
    auto from = query(a.at("x_px"), a.at("y_px"), info);
    if (a.contains("to_px")) {
        auto to             = query(a.at("to_px")[0], a.at("to_px")[1], info["to"]);
        info["delta_mm"]    = xyz(to - from);
        info["distance_mm"] = (to - from).norm();
    }
    return info;
}
} // namespace SlicerKlein::App::Automation
