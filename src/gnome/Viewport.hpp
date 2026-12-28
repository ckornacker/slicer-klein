// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "application/Slicing.hpp"
#include <adwaita.h>
#include <functional>
#include <memory>
#include <optional>

namespace SlicerKlein::Gnome {
// Transient world-space hits. Reproject them on every redraw, including camera changes.
struct Measurement
{
    std::optional<App::Vec> first, second;
    void                    place(App::Vec point);
    std::string             distance() const;
};

class Viewport
{
public:
    explicit Viewport(GtkGLArea* area);
    void copy_preferences(const Viewport& source);
    void show(const App::Plate& plate, App::Vec bed, std::shared_ptr<const App::Result> result, const App::BedAssets& assets = {});
    void layer(size_t number, bool isolate);
    void zoom(float factor);
    void fit(bool model = false);
    void top();
    void animate_quarter_turn();
    void redraw();
    void queue_view();
    bool axis_view() const { return aligned; }
    std::function<void(int, bool, int, App::Vec)>                 select;
    std::function<void(int, const std::vector<App::BrushPoint>&)> stroke;
    void                                                          direction(float azimuth, float inclination);
    unsigned                                                      scheme = 0, tool = 0, features = 31, markers = 0;
    size_t                                                        start_layer = 1, move_limit = 0;
    bool                               model_only = false, picking_surface = false, labels = false, handles = false;
    std::optional<Measurement>         measurement;
    void                               attach_guides(GtkDrawingArea* overlay);
    bool                               perspective = true, reverse_zoom = false, swap_buttons = false;
    std::map<unsigned, std::string>    colors;
    std::function<void(int, App::Vec)> move;
    std::function<void(std::string)>   failure;

private:
    struct Ray
    {
        Eigen::Vector3d start, direction;
    };
    struct Vertex
    {
        App::Vec position, color_or_normal;
    };
    App::BedAssets         assets;
    static constexpr float axis_length = 35.f;
    bool                   bed_dirty   = true;
    unsigned               bed_vbo = 0, bed_texture = 0, bed_shader = 0;
    static unsigned        program(const char* vertex, const char* fragment);
    void                   bind_vertices(unsigned buffer);
    void                   upload_bed();
    void                   draw_bed(const Eigen::Matrix4f& matrix);
    void                   draw_axis_labels(cairo_t*, int width, int height) const;

    GtkGLArea*                                               area;
    GtkDrawingArea*                                          guides = nullptr;
    void                                                     draw_guides(cairo_t*, int, int);
    Eigen::Vector2f                                          project_point(const App::Vec&) const;
    Eigen::Vector2f                                          handle_origin() const;
    Eigen::Vector2f                                          handle_vector(int axis) const;
    int                                                      handle_at(double x, double y) const;
    int                                                      axis       = -1;
    App::Vec                                                 drag_start = App::Vec::Zero();
    std::unique_ptr<AdwAnimation, decltype(&g_object_unref)> turn{nullptr, g_object_unref};
    App::Plate                                               plate;
    App::Vec                                                 bed = App::Vec::Zero();
    std::shared_ptr<const App::Result>                       result;
    size_t                                                   number  = 0;
    bool                                                     isolate = false, dirty = true;
    float                                                    yaw = 0, pitch = 0, scale = 1, initial_scale = 1;
    App::Vec                                                 center = App::Vec::Zero(), origin = App::Vec::Zero();
    App::Bounds                                              model_bounds;
    float                                                    draft_diameter = 1;
    float                                                    start_yaw = 0, start_pitch = 0;
    unsigned                                                 shader = 0, vao = 0, vbo = 0;
    unsigned                                                 path_shader = 0, path_vao = 0, path_vbo = 0;
    unsigned                                                 marker_vbo = 0;
    std::vector<std::pair<size_t, size_t>>                   marker_ranges;
    unsigned                                                 framebuffer = 0, color_buffer = 0, depth_buffer = 0;
    int                                                      width = 0, height = 0;
    int                                                      bed_vertices = 0;
    bool                                                     aligned      = false;
    Ray                                                      pointer_ray(double x, double y) const;
    Eigen::Matrix4f                                          camera() const;
    void                                                     upload();
    void                                                     render();
    void                                                     draw_models();
    void                                                     draw_paths(const Eigen::Matrix4f& matrix);
    void                                                     resize(int w, int h);
    int                                                      pick(double x, double y, int* face = nullptr, App::Vec* point = nullptr) const;
    std::vector<App::BrushPoint>                             points;
    int                                                      painting = -1;
    double                                                   begin_x = 0, begin_y = 0;
    bool                                                     dragged      = false;
    int                                                      moving       = -1;
    App::Vec                                                 displacement = App::Vec::Zero();
    void                                                     drag(double dx, double dy);
    void                                                     release();
};
} // namespace SlicerKlein::Gnome
