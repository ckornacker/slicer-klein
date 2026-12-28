#include "Viewport.hpp"
#include <algorithm>
#include <cmath>

namespace Slic3r::Gnome {
using namespace App;
using Screen = Eigen::Vector2f;
static const Screen behind_camera(-10000, -10000);

void Measurement::place(Vec point)
{
    if (!first || second) {
        first = point;
        second.reset();
    } else
        second = point;
}

std::string Measurement::distance() const
{
    g_autofree char* text = g_strdup_printf("%.2f mm", (*second - *first).norm());
    return text;
}

void Viewport::attach_guides(GtkDrawingArea* overlay)
{
    guides = overlay;
    gtk_drawing_area_set_draw_func(
        overlay, [](GtkDrawingArea*, cairo_t* cr, int w, int h, gpointer data) { static_cast<Viewport*>(data)->draw_guides(cr, w, h); },
        this, nullptr);
}

void Viewport::queue_view()
{
    gtk_gl_area_queue_render(area);
    if (guides)
        gtk_widget_queue_draw(GTK_WIDGET(guides));
}

Screen Viewport::project_point(const Vec& point) const
{
    Eigen::Vector4f clip = camera() * point.homogeneous();
    if (clip.w() <= .0001f)
        return behind_camera;
    return Screen((1 + clip.x() / clip.w()) * .5f * gtk_widget_get_width(GTK_WIDGET(area)),
                  (1 - clip.y() / clip.w()) * .5f * gtk_widget_get_height(GTK_WIDGET(area)));
}

Screen Viewport::handle_origin() const
{
    auto box = plate.parts[plate.selected].bounds();
    return project_point(box.center() + displacement);
}

Screen Viewport::handle_vector(int axis) const
{
    auto   box   = plate.parts[plate.selected].bounds();
    Screen delta = project_point(box.center() + displacement + Vec::Unit(axis)) - handle_origin();
    if (delta.norm() < .001f)
        return Screen::Zero();
    return delta.normalized() * 68.f;
}

int Viewport::handle_at(double x, double y) const
{
    if (!handles || plate.selected < 0 || plate.locked || result || stroke || picking_surface)
        return -1;
    Screen d = Screen(x, y) - handle_origin();
    for (int i = 0; i < 3; ++i) {
        auto v = handle_vector(i);
        if (!v.isZero() && (v - d).norm() < 16)
            return i;
    }
    return -1;
}

void Viewport::draw_guides(cairo_t* cr, int width, int height)
{
    if (result || plate.parts.empty() || (!labels && !handles && !measurement))
        return;
    g_autoptr(PangoLayout) layout = gtk_widget_create_pango_layout(GTK_WIDGET(area), "");
    pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
    pango_layout_set_single_paragraph_mode(layout, true);
    pango_layout_set_width(layout, 160 * PANGO_SCALE);
    auto text = [&](const std::string& value) {
        pango_layout_set_text(layout, value.c_str(), -1);
        int w, h;
        pango_layout_get_pixel_size(layout, &w, &h);
        return Screen(w, h);
    };
    auto write = [&](Screen pos, Screen size) {
        cairo_set_source_rgb(cr, 1, 1, 1);
        cairo_move_to(cr, std::round(pos.x() - size.x() / 2), std::round(pos.y() - size.y() / 2));
        pango_cairo_show_layout(cr, layout);
    };
    auto badge = [&](Screen pos, Screen size) {
        Screen half = size * .5f + Screen(10, 5);
        cairo_set_source_rgba(cr, .08, .09, .11, .9);
        cairo_set_line_width(cr, 10);
        cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
        cairo_rectangle(cr, pos.x() - half.x() + 5, pos.y() - half.y() + 5, half.x() * 2 - 10, half.y() * 2 - 10);
        cairo_stroke_preserve(cr);
        cairo_fill(cr);
        write(pos, size);
    };
    if (measurement) {
        if (!measurement->first)
            return;
        const Screen a    = project_point(*measurement->first);
        const Screen b    = measurement->second ? project_point(*measurement->second) : behind_camera;
        const bool   pair = a != behind_camera && b != behind_camera;
        Screen       along(1, 0);
        if (pair && (b - a).norm() > 1)
            along = (b - a).normalized();

        // A white casing keeps the dimension legible over light and dark filaments.
        auto line = [&](Screen from, Screen to) {
            cairo_move_to(cr, from.x(), from.y());
            cairo_line_to(cr, to.x(), to.y());
            cairo_set_source_rgb(cr, 1, 1, 1);
            cairo_set_line_width(cr, 5);
            cairo_stroke_preserve(cr);
            cairo_set_source_rgb(cr, .06, .16, .3);
            cairo_set_line_width(cr, 2.5);
            cairo_stroke(cr);
        };
        auto marker = [&](Screen point, Screen offset, const char* name) {
            if (point.x() < 0 || point.x() > width || point.y() < 0 || point.y() > height)
                return;
            Screen label = point + offset * 25;
            if (label.x() < 13 || label.x() > width - 13 || label.y() < 13 || label.y() > height - 13)
                label = point - offset * 25;
            line(point, label);
            for (float radius : {5.f, 12.f}) {
                auto center = radius == 5 ? point : label;
                cairo_arc(cr, center.x(), center.y(), radius, 0, 2 * M_PI);
                cairo_set_source_rgb(cr, .07, .27, .57);
                cairo_fill_preserve(cr);
                cairo_set_source_rgb(cr, 1, 1, 1);
                cairo_set_line_width(cr, 2);
                cairo_stroke(cr);
            }
            write(label, text(name));
        };
        if (pair) {
            line(a, b);
            // Offset the readout perpendicular to the line, even for coincident hits.
            Screen normal(along.y(), -along.x());
            if (normal.y() > 0)
                normal = -normal;
            auto   size   = text(measurement->distance());
            Screen half   = size * .5f + Screen(10, 5);
            Screen middle = (a + b) * .5f;
            Screen offset = normal * (half.dot(normal.cwiseAbs()) + 15);
            Screen pos    = middle + offset;
            if (pos.y() < half.y() + 56 || pos.x() < half.x() || pos.x() > width - half.x())
                pos = middle - offset;
            if (pos.x() >= half.x() && pos.x() <= width - half.x() && pos.y() >= half.y() && pos.y() <= height - half.y())
                badge(pos, size);
        }
        marker(a, -along, "A");
        marker(b, along, "B");
        return;
    }
    const bool show = handles && plate.selected >= 0 && !plate.locked && !stroke && !picking_surface;
    if (labels) {
        // Draw the selected label first. Suppress overlapping names on dense plates.
        std::vector<Eigen::AlignedBox2f> occupied;
        for (int j = 0; j < int(plate.parts.size()) && occupied.size() < 100; ++j) {
            int         i      = plate.selected < 0 ? j : (plate.selected + j) % int(plate.parts.size());
            const auto& p      = plate.parts[i];
            auto        box    = p.bounds();
            Vec         center = box.center();
            if (i == moving || (moving >= 0 && plate.includes(moving) && plate.includes(i)))
                center += displacement;
            auto   size = text(p.name);
            Screen pos  = project_point(center);
            if (show && i == plate.selected)
                pos.y() -= 102;
            Screen half = size * .5f + Screen(10, 5);
            if (pos.x() < half.x() || pos.x() > width - half.x() || pos.y() < half.y() + 56 || pos.y() > height - half.y() - 56)
                continue;
            Eigen::AlignedBox2f bounds(pos - half, pos + half);
            if (std::any_of(occupied.begin(), occupied.end(), [&](auto& b) { return b.intersects(bounds); }))
                continue;
            occupied.push_back(bounds);
            badge(pos, size);
        }
    }
    if (!show)
        return;
    Screen center = handle_origin();
    for (int axis = 0; axis < 3; ++axis) {
        auto v = handle_vector(axis);
        if (v.isZero())
            continue;
        Screen end = center + v;
        cairo_set_line_width(cr, 3);
        if (axis == 0)
            cairo_set_source_rgb(cr, .73, .11, .15);
        else if (axis == 1)
            cairo_set_source_rgb(cr, .07, .45, .25);
        else
            cairo_set_source_rgb(cr, .1, .35, .76);
        cairo_move_to(cr, center.x(), center.y());
        cairo_line_to(cr, end.x(), end.y());
        cairo_stroke(cr);
        cairo_arc(cr, end.x(), end.y(), 13, 0, 2 * M_PI);
        cairo_fill_preserve(cr);
        cairo_set_line_width(cr, 2);
        cairo_set_source_rgb(cr, 1, 1, 1);
        cairo_stroke(cr);
        write(end, text(std::string(1, "XYZ"[axis])));
    }
}
} // namespace Slic3r::Gnome
