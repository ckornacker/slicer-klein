#include "Viewport.hpp"
#include <epoxy/gl.h>
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace SlicerKlein::Gnome {
using namespace App;
namespace {
struct Strand
{
    Vec   start, end, tint;
    float width, height;
};
Vec slot_tint(const std::map<unsigned, std::string>& colors, unsigned id)
{
    static const Vec palette[] = {Vec(.99, .48, .19), Vec(.24, .62, .97), Vec(.31, .77, .53), Vec(.74, .49, .95),
                                  Vec(.85, .22, .37), Vec(.96, .75, .22), Vec(.22, .74, .78), Vec(.77, .77, .77)};
    GdkRGBA          c{};
    if (colors.count(id) && gdk_rgba_parse(&c, colors.at(id).c_str()))
        return Vec(c.red, c.green, c.blue);
    return palette[(id - 1) % 8];
}
unsigned compile(GLenum type, const char* code)
{
    unsigned shader = glCreateShader(type);
    glShaderSource(shader, 1, &code, nullptr);
    glCompileShader(shader);
    int ok;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char msg[512]{};
        glGetShaderInfoLog(shader, sizeof(msg), nullptr, msg);
        glDeleteShader(shader);
        throw std::runtime_error(msg);
    }
    return shader;
}
const char* path_vertex    = R"(#version 330 core
layout(location = 0) in vec3 a;
layout(location = 1) in vec3 b;
layout(location = 2) in vec3 tint;
layout(location = 3) in vec2 size;
uniform mat4 camera;
out vec3 color;
// A triangle strip around the perimeter of each extruded segment.
// Positions are nozzle heights. A deposited strand extends down from the nozzle.
void main() {
    vec2 dir = normalize(b.xy-a.xy);
    vec3 n = vec3(-dir.y,dir.x,0);
    int edge = (gl_VertexID/2)%4;
    float side = edge==0 || edge==1 ? -1.0 : 1.0;
    float bottom = edge==0 || edge==3 ? 1.0 : 0.0;
    vec3 pos = gl_VertexID%2==0 ? a : b;
    pos += n*(size.x*0.5*side);
    pos.z -= size.y*bottom;
    if(tint.r<0.0){gl_Position=vec4(2,2,2,1);color=vec3(0);return;}
    color = tint*(0.84 + dot(n,vec3(-.25,-.36,0))*side - 0.24*bottom);
    gl_Position = camera*vec4(pos,1.0);
}
)";
const char* mesh_vertex    = R"(#version 330 core
layout(location = 0) in vec3 position;
layout(location = 1) in vec3 color_or_normal;
uniform mat4 camera;
uniform mat4 model;
uniform vec3 filament;
uniform bool lit;
out vec3 color;
void main() {
    vec4 point = vec4(position, 1.0);
    color = color_or_normal;
    if (lit) {
        point = model * point;
        // Keep the light fixed as the part turns.
        vec3 n = normalize(mat3(model) * color_or_normal);
        float light = .65 + .39 * dot(n, vec3(-.35, -.52, .78)) + .14 * n.z;
        color = filament * max(.35, light);
    }
    gl_Position = camera * point;
}
)";
const char* solid_fragment = R"(#version 330 core
in vec3 color;
out vec4 pixel;
void main() { pixel = vec4(color,1.0); }
)";
} // namespace

unsigned Viewport::program(const char* vertex, const char* fragment)
{
    auto vert   = compile(GL_VERTEX_SHADER, vertex);
    auto frag   = compile(GL_FRAGMENT_SHADER, fragment);
    auto output = glCreateProgram();
    glAttachShader(output, vert);
    glAttachShader(output, frag);
    glLinkProgram(output);
    glDeleteShader(vert);
    glDeleteShader(frag);
    int ok;
    glGetProgramiv(output, GL_LINK_STATUS, &ok);
    if (!ok) {
        glDeleteProgram(output);
        throw std::runtime_error("Unable to link the viewport shaders.");
    }
    return output;
}

Viewport::Viewport(GtkGLArea* widget) : area(widget)
{
    auto target = adw_callback_animation_target_new([](double, gpointer data) { gtk_gl_area_queue_render(GTK_GL_AREA(data)); }, area,
                                                    nullptr);
    turn.reset(adw_timed_animation_new(GTK_WIDGET(area), -M_PI_2, 0, 320, target));
    adw_timed_animation_set_easing(ADW_TIMED_ANIMATION(turn.get()), ADW_EASE_IN_OUT_SINE);
    g_signal_connect_object(adw_style_manager_get_default(), "notify::dark", G_CALLBACK(gtk_gl_area_queue_render), area, G_CONNECT_SWAPPED);
    gtk_gl_area_set_auto_render(area, false);
    gtk_gl_area_set_allowed_apis(area, GDK_GL_API_GL);
    gtk_gl_area_set_required_version(area, 3, 3);
    g_signal_connect(area, "resize", G_CALLBACK(+[](GtkGLArea*, int, int, Viewport* view) { view->queue_view(); }), this);
    g_signal_connect(area, "render", G_CALLBACK(+[](GtkGLArea*, GdkGLContext*, Viewport* v) -> gboolean {
                         try {
                             v->render();
                         } catch (const std::exception& e) {
                             g_autoptr(GError) error = g_error_new_literal(G_IO_ERROR, G_IO_ERROR_FAILED, e.what());
                             gtk_gl_area_set_error(v->area, error);
                             if (v->failure)
                                 v->failure(e.what());
                         }
                         return true;
                     }),
                     this);
    g_signal_connect(area, "unrealize", G_CALLBACK(+[](GtkGLArea*, Viewport* v) { v->release(); }), this);
    auto scroll = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
    g_signal_connect(scroll, "scroll", G_CALLBACK(+[](GtkEventControllerScroll*, double, double y, Viewport* v) -> gboolean {
                         v->zoom(std::pow(1.13, v->reverse_zoom ? y : -y));
                         return true;
                     }),
                     this);
    gtk_widget_add_controller(GTK_WIDGET(area), scroll);
    for (unsigned button : {1u, 2u, 3u}) {
        auto drag = gtk_gesture_drag_new();
        gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(drag), button);
        g_signal_connect(drag, "drag-begin", G_CALLBACK(+[](GtkGestureDrag* g, double x, double y, Viewport* v) {
                             adw_animation_skip(v->turn.get());
                             v->moving  = -1;
                             v->axis    = -1;
                             v->begin_x = x;
                             v->begin_y = y;
                             v->dragged = false;
                             if (v->stroke && gtk_gesture_single_get_button(GTK_GESTURE_SINGLE(g)) == 1) {
                                 BrushPoint point;
                                 v->points.clear();
                                 v->painting = v->pick(x, y, &point.face, &point.hit);
                                 if (v->painting >= 0) {
                                     v->points.push_back(point);
                                     return;
                                 }
                             }
                             v->displacement.setZero();
                             if (!v->result && !v->plate.locked && !v->picking_surface && !v->stroke &&
                                 gtk_gesture_single_get_button(GTK_GESTURE_SINGLE(g)) == 1) {
                                 v->axis = v->handle_at(x, y);
                                 if (v->axis >= 0) {
                                     v->moving     = v->plate.selected;
                                     v->drag_start = v->plate.parts[v->moving].bounds().center();
                                 } else
                                     v->moving = v->pick(x, y, nullptr, &v->drag_start);
                             }
                             v->start_yaw   = v->yaw;
                             v->start_pitch = v->pitch;
                             v->origin      = v->center;
                         }),
                         this);
        g_signal_connect(drag, "drag-update", G_CALLBACK(+[](GtkGestureDrag* g, double dx, double dy, Viewport* v) {
                             // GtkGestureClick can still emit released at the end of a camera drag.
                             v->dragged |= gtk_drag_check_threshold(GTK_WIDGET(v->area), 0, 0, dx, dy);
                             if (v->painting >= 0 && gtk_gesture_single_get_button(GTK_GESTURE_SINGLE(g)) == 1) {
                                 BrushPoint point;
                                 if (v->stroke && v->points.size() < 512 &&
                                     v->pick(v->begin_x + dx, v->begin_y + dy, &point.face, &point.hit) == v->painting &&
                                     (v->points.back().face != point.face || (v->points.back().hit - point.hit).norm() > .25f))
                                     v->points.push_back(point);
                                 return;
                             }
                             if (v->moving >= 0 || gtk_gesture_single_get_button(GTK_GESTURE_SINGLE(g)) == (v->swap_buttons ? 3u : 1u)) {
                                 if (v->moving >= 0) {
                                     v->drag(dx, dy);
                                     return;
                                 }
                                 if (!v->dragged)
                                     return;
                                 v->aligned = false;
                                 v->yaw     = v->start_yaw + dx * 0.008;
                                 v->pitch   = std::clamp(float(v->start_pitch + dy * 0.008), 0.f, float(M_PI));
                             } else {
                                 float           w = gtk_widget_get_width(GTK_WIDGET(v->area));
                                 float           h = gtk_widget_get_height(GTK_WIDGET(v->area));
                                 Eigen::Vector4f delta(2 * dx / w, -2 * dy / h, 0, 0);
                                 v->center = v->origin - (v->camera().inverse() * delta).head<3>();
                             }
                             v->queue_view();
                         }),
                         this);
        g_signal_connect(drag, "drag-end", G_CALLBACK(+[](GtkGestureDrag* g, double, double, Viewport* v) {
                             if (v->painting >= 0 && gtk_gesture_single_get_button(GTK_GESTURE_SINGLE(g)) == 1) {
                                 auto callback = v->stroke;
                                 int  index    = std::exchange(v->painting, -1);
                                 try {
                                     if (callback)
                                         callback(index, v->points);
                                 } catch (const std::exception& e) {
                                     if (v->failure)
                                         v->failure(e.what());
                                 }
                                 v->points.clear();
                                 return;
                             }
                             int index = std::exchange(v->moving, -1);
                             if (index >= 0 && v->move && !v->displacement.isZero()) {
                                 Vec position = v->plate.parts[index].position + v->displacement;
                                 v->displacement.setZero();
                                 v->move(index, position);
                                 v->queue_view();
                             }
                         }),
                         this);
        gtk_widget_add_controller(GTK_WIDGET(area), GTK_EVENT_CONTROLLER(drag));
    }
    auto click = gtk_gesture_click_new();
    g_signal_connect(click, "released", G_CALLBACK(+[](GtkGestureClick* gesture, int count, double x, double y, Viewport* v) {
                         if (v->dragged || v->stroke || v->handle_at(x, y) >= 0)
                             return;
                         if (count == 2 && !v->picking_surface)
                             v->fit(true);
                         else if (!v->result && v->select) {
                             int face  = -1;
                             Vec point = Vec::Zero();
                             int hit   = v->pick(x, y, &face, &point);
                             if (hit >= 0)
                                 v->select(hit,
                                           (gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(gesture)) &
                                            (GDK_CONTROL_MASK | GDK_SHIFT_MASK)) != 0,
                                           face, point);
                         }
                     }),
                     this);
    gtk_widget_add_controller(GTK_WIDGET(area), GTK_EVENT_CONTROLLER(click));
    auto pinch = gtk_gesture_zoom_new();
    g_signal_connect(pinch, "begin", G_CALLBACK(+[](GtkGesture*, GdkEventSequence*, Viewport* v) { v->initial_scale = v->scale; }), this);
    g_signal_connect(pinch, "scale-changed", G_CALLBACK(+[](GtkGestureZoom*, double s, Viewport* v) {
                         v->scale = v->initial_scale;
                         v->zoom(s);
                     }),
                     this);
    gtk_widget_add_controller(GTK_WIDGET(area), GTK_EVENT_CONTROLLER(pinch));
}

void Viewport::release()
{
    gtk_gl_area_make_current(area);
    if (!gtk_gl_area_get_error(area)) {
        glDeleteProgram(bed_shader);
        glDeleteTextures(1, &bed_texture);
        glDeleteBuffers(1, &bed_vbo);
        glDeleteBuffers(1, &vbo);
        glDeleteVertexArrays(1, &vao);
        glDeleteProgram(shader);
        glDeleteBuffers(1, &marker_vbo);
        glDeleteBuffers(1, &path_vbo);
        glDeleteVertexArrays(1, &path_vao);
        glDeleteProgram(path_shader);
        glDeleteFramebuffers(1, &framebuffer);
        glDeleteRenderbuffers(1, &color_buffer);
        glDeleteRenderbuffers(1, &depth_buffer);
    }
    vbo = vao = shader = path_vbo = path_vao = path_shader = 0;
    framebuffer = color_buffer = depth_buffer = width = height = 0;
    bed_shader = bed_vbo = bed_texture = 0;
    bed_dirty = dirty = true;
}
void Viewport::copy_preferences(const Viewport& source)
{
    perspective  = source.perspective;
    reverse_zoom = source.reverse_zoom;
    swap_buttons = source.swap_buttons;
}

void Viewport::show(const Plate& next, Vec next_bed, std::shared_ptr<const Result> preview, const BedAssets& next_assets)
{
    if (bed != next_bed || assets.model != next_assets.model || assets.texture != next_assets.texture) {
        assets    = next_assets;
        bed_dirty = true;
    }
    bool reset = bed != next_bed || plate.parts.empty();
    // Transforms and filament colors are draw parameters. Keep immutable meshes on the GPU across edits.
    bool same_meshes = std::equal(plate.parts.begin(), plate.parts.end(), next.parts.begin(), next.parts.end(),
                                  [](const Part& a, const Part& b) { return a.mesh == b.mesh; });
    dirty            = dirty || reset || result != preview || !same_meshes;
    adw_animation_skip(turn.get());
    moving = -1;
    displacement.setZero();
    axis     = -1;
    painting = -1;
    bed      = next_bed;
    plate    = next;
    result   = std::move(preview);
    number   = result ? result->layers.size() : 0;
    model_bounds.setEmpty();
    for (const auto& part : plate.parts)
        model_bounds.extend(part.bounds());
    if (plate.parts.empty() && result)
        model_bounds = result->extent;
    if (model_only && !model_bounds.isEmpty()) {
        center = model_bounds.center();
        // Fit once per draft. Empty corners of the bounding box would make round shapes too small.
        float radius_squared = 0;
        for (const auto& part : plate.parts) {
            auto relative = part.transform();
            relative.translation() -= center;
            for (const auto& vertex : *part.mesh)
                radius_squared = std::max(radius_squared, (relative * vertex).squaredNorm());
        }
        draft_diameter = std::max(.01f, 2 * std::sqrt(radius_squared));
    } else if (reset)
        fit();
    queue_view();
}
void Viewport::animate_quarter_turn()
{
    // The edit is already committed. Animate only the remaining visual offset to the new orientation.
    adw_animation_play(turn.get());
}
void Viewport::redraw()
{
    dirty = true;
    queue_view();
}
void Viewport::layer(size_t value, bool single)
{
    if (!result)
        return;
    number  = std::clamp(value, size_t(1), result->layers.size());
    isolate = single;
    queue_view();
}
void Viewport::zoom(float factor)
{
    scale = std::clamp(scale * factor, 0.3f, 40.f);
    queue_view();
}
void Viewport::direction(float azimuth, float inclination)
{
    yaw     = azimuth;
    pitch   = inclination;
    aligned = pitch == 0 || pitch == float(M_PI) || (pitch == float(M_PI_2) && std::remainder(yaw, float(M_PI_2)) == 0);
    queue_view();
}
void Viewport::top() { direction(0, 0); }
void Viewport::fit(bool model)
{
    center  = Vec(bed.x() / 2, bed.y() / 2, 0);
    scale   = 1;
    aligned = false;
    // The slicer's home view looks from the origin towards the far corner.
    yaw = pitch = float(M_PI_4);
    if (model && !model_bounds.isEmpty()) {
        center = model_bounds.center();
        if (!model_only)
            scale = std::clamp(std::max(bed.x(), bed.y()) / std::max(model_bounds.sizes().norm(), 1.f), 0.3f, 40.f);
    }
    queue_view();
}

Eigen::Matrix4f Viewport::camera() const
{
    float w = std::max(1, gtk_widget_get_width(GTK_WIDGET(area))), h = std::max(1, gtk_widget_get_height(GTK_WIDGET(area)));
    auto  rotation = Eigen::AngleAxisf(-pitch, Vec::UnitX()) * Eigen::AngleAxisf(yaw, Vec::UnitZ());
    float diagonal = model_bounds.isEmpty() ? 1.f : model_bounds.sizes().norm();
    float unit;
    if (model_only) {
        // Fit the sphere enclosing the draft so orbiting cannot change the zoom.
        // At an eye distance of at least three radii, 10% spare room also covers perspective.
        unit = .9f * scale * std::min(w, h) / draft_diameter;
    } else {
        // Leave room for the near corner and handle at 45 degrees, even in a short window.
        unit = scale * std::min(w / 1.53f, h / 1.28f) / std::max(bed.x(), bed.y());
    }

    // One world-space eye distance, independent of the window and zoom. At the focus plane
    // both projections have the same pixels/mm. Vertical FOV = 2 atan(h / (2 * unit * distance)).
    const float     distance   = std::max({1000.f, 3.8f * std::max(bed.x(), bed.y()), 2.f * bed.z(), 1.5f * diagonal});
    const float     depth      = .75f * distance;
    Eigen::Matrix4f projection = Eigen::Matrix4f::Identity();
    projection(0, 0)           = 2 * unit / w;
    projection(1, 1)           = 2 * unit / h;
    projection(2, 2)           = -1 / depth;
    if (perspective && !aligned) {
        // OpenGL frustum with near/far at distance +/- depth, normalized to w=1 at the target.
        projection(2, 3) = depth / distance;
        projection(3, 2) = -1 / distance;
    }
    return projection * (rotation * Eigen::Translation3f(-center)).matrix();
}

Viewport::Ray Viewport::pointer_ray(double x, double y) const
{
    const double          u       = 2 * x / gtk_widget_get_width(GTK_WIDGET(area)) - 1;
    const double          v       = 1 - 2 * y / gtk_widget_get_height(GTK_WIDGET(area));
    const Eigen::Matrix4d inverse = camera().cast<double>().inverse();
    const Eigen::Vector3d start   = (inverse * Eigen::Vector4d(u, v, -1, 1)).hnormalized();
    const Eigen::Vector3d end     = (inverse * Eigen::Vector4d(u, v, 1, 1)).hnormalized();
    return {start, end - start};
}

void Viewport::drag(double dx, double dy)
{
    if (std::hypot(dx, dy) < 4)
        displacement.setZero();
    else {
        if (axis >= 0) {
            // Invert the projected axis, including its change in depth along the drag.
            auto            matrix  = camera();
            Eigen::Vector4f clip    = matrix * drag_start.homogeneous();
            Eigen::Vector4f step    = matrix.col(axis);
            Eigen::Vector2f tangent = step.head<2>() - clip.head<2>() * (step.w() / clip.w());
            tangent.x() *= .5f * gtk_widget_get_width(GTK_WIDGET(area));
            tangent.y() *= -.5f * gtk_widget_get_height(GTK_WIDGET(area));
            if (tangent.squaredNorm() < 1.e-6f)
                return;
            float offset       = tangent.dot(Eigen::Vector2f(dx, dy)) / tangent.squaredNorm();
            displacement[axis] = offset * clip.w() / std::max(.001f, 1 - offset * step.w());
        } else {
            // Intersect both pointer rays with the horizontal plane through the original hit.
            auto on_plane = [&](double x, double y) -> Vec {
                auto [a, d] = pointer_ray(x, y);
                if (std::abs(d.z()) < 1.e-6f)
                    return drag_start;
                return (a + d * ((drag_start.z() - a.z()) / d.z())).cast<float>();
            };
            displacement     = on_plane(begin_x + dx, begin_y + dy) - on_plane(begin_x, begin_y);
            displacement.z() = 0;
        }
        auto box = plate.parts[moving].bounds();
        if (plate.includes(moving))
            for (size_t i = 0; i < plate.parts.size(); ++i)
                if (plate.includes(i))
                    box.extend(plate.parts[i].bounds());
        for (int i = 0; i < 3; ++i)
            if (displacement[i] != 0 && box.sizes()[i] <= bed[i])
                displacement[i] = std::clamp(displacement[i], -box.min()[i], bed[i] - box.max()[i]);
    }
    queue_view();
}

int Viewport::pick(double x, double y, int* face, Vec* point) const
{
    auto [start, dir] = pointer_ray(x, y);
    double nearest    = 1;
    int    hit        = -1;
    for (size_t i = 0; i < plate.parts.size(); ++i) {
        Bounds box  = plate.parts[i].bounds();
        double near = 0, far = nearest;
        for (int k = 0; k < 3; ++k) {
            if (std::abs(dir[k]) < 1e-6f) {
                if (start[k] < box.min()[k] || start[k] > box.max()[k])
                    far = -1;
                continue;
            }
            double a = (box.min()[k] - start[k]) / dir[k], b = (box.max()[k] - start[k]) / dir[k];
            near = std::max(near, std::min(a, b));
            far  = std::min(far, std::max(a, b));
        }
        if (near > far || near >= nearest)
            continue;
        // A distant ray can hit a long, very narrow triangle. Keep the cross
        // products and barycentric weights in double precision until the final hit.
        const auto&           part      = plate.parts[i];
        const Eigen::Affine3d world     = part.transform().cast<double>();
        const auto            transform = world.inverse();
        const Eigen::Vector3d ray = transform.linear() * dir, origin = transform * start;
        const auto&           mesh = *part.mesh;
        for (size_t j = 0; j < mesh.size(); j += 3) {
            const Eigen::Vector3d vertex = mesh[j].cast<double>();
            const Eigen::Vector3d u = mesh[j + 1].cast<double>() - vertex, v = mesh[j + 2].cast<double>() - vertex;
            const Eigen::Vector3d p   = ray.cross(v);
            double                det = u.dot(p);
            if (std::abs(det) < 1e-8)
                continue;
            const Eigen::Vector3d t = origin - vertex;
            double                a = t.dot(p) / det;
            if (a < 0 || a > 1)
                continue;
            const Eigen::Vector3d q = t.cross(u);
            double                b = ray.dot(q) / det;
            if (b < 0 || a + b > 1)
                continue;
            double depth = v.dot(q) / det;
            if (depth > 0 && depth < nearest) {
                nearest = depth;
                hit     = i;
                if (face)
                    *face = int(j / 3);
                if (point)
                    *point = (world * (vertex + a * u + b * v)).cast<float>();
            }
        }
    }
    return hit;
}

void Viewport::upload()
{
    std::vector<Vertex> buffer;
    if (!result) {
        for (const auto& part : plate.parts) {
            const auto& mesh = *part.mesh;
            for (size_t n = 0; n < mesh.size(); n += 3) {
                Vec normal = (mesh[n + 1] - mesh[n]).cross(mesh[n + 2] - mesh[n]).normalized();
                for (size_t j = 0; j < 3; ++j)
                    buffer.push_back({mesh[n + j], normal});
            }
        }
    }
    glBufferData(GL_ARRAY_BUFFER, buffer.size() * sizeof(Vertex), buffer.data(), GL_STATIC_DRAW);
    if (result) {
        glBindBuffer(GL_ARRAY_BUFFER, path_vbo);
        const Vec           palette[] = {Vec(.97, .41, .13), Vec(.18, .55, .92), Vec(.16, .71, .42), Vec(1, .73, .19), Vec(.60, .38, .84)};
        std::vector<Strand> lines;
        lines.reserve(result->paths.size());
        const Vec cold(.16, .42, .90), warm(1, .29, .12);
        size_t    layer = 0;
        for (auto& path : result->paths) {
            while (layer + 1 < result->layers.size() && lines.size() >= result->layers[layer].end)
                ++layer;
            Vec tint = palette[int(path.feature)];
            if (scheme == 1)
                tint = slot_tint(colors, path.slot);
            else if (scheme > 1) {
                const float values[] = {path.speed / 300,
                                        path.flow() / 30,
                                        path.width / .8f,
                                        path.height / .4f,
                                        result->layers[layer].seconds / 60,
                                        (path.temperature - 150) / 130,
                                        path.fan / 100};
                float       v        = std::clamp(values[scheme - 2], 0.f, 1.f);
                tint                 = cold * (1 - v) + warm * v;
            }
            if (!(features & (1 << int(path.feature))) || (tool && tool != path.slot))
                tint = Vec::Constant(-1);
            lines.push_back({path.start, path.end, tint, path.width, path.height});
        }
        glBufferData(GL_ARRAY_BUFFER, lines.size() * sizeof(Strand), lines.data(), GL_STATIC_DRAW);
        marker_ranges.clear();
        if (markers) {
            std::vector<Vertex> overlay;
            const Vec           inks[] = {Vec(.15, .55, 1), Vec(1, .2, .3), Vec(.3, 1, .4), Vec(.7, .3, 1), Vec(1, .95, .1)};
            for (auto& event : result->events)
                if (markers & (1 << int(event.type))) {
                    Vec ink = inks[int(event.type)];
                    if (event.type == Event::Travel || event.type == Event::Wipe) {
                        overlay.push_back({event.from + Vec(0, 0, .05), ink});
                        overlay.push_back({event.to + Vec(0, 0, .05), ink});
                    } else {
                        overlay.push_back({event.from, ink});
                        overlay.push_back({event.from + Vec(0, 0, 1.3), ink});
                    }
                    marker_ranges.emplace_back(event.layer, event.path);
                }
            glBindBuffer(GL_ARRAY_BUFFER, marker_vbo);
            glBufferData(GL_ARRAY_BUFFER, overlay.size() * sizeof(Vertex), overlay.data(), GL_STATIC_DRAW);
        }
        glBindBuffer(GL_ARRAY_BUFFER, vbo);
    }
    dirty = false;
}

void Viewport::draw_models()
{
    auto model    = glGetUniformLocation(shader, "model");
    auto filament = glGetUniformLocation(shader, "filament");
    glUniform1i(glGetUniformLocation(shader, "lit"), GL_TRUE);
    int first = 0;
    for (size_t i = 0; i < plate.parts.size(); ++i) {
        const auto& part      = plate.parts[i];
        auto        transform = part.transform();
        Vec         color     = slot_tint(colors, part.slot);
        if (!part.printable)
            color = Vec(.48, .48, .48);
        if (!plate.includes(int(i)))
            color = color * .45f + Vec(.24, .28, .33);
        else if (adw_animation_get_state(turn.get()) == ADW_ANIMATION_PLAYING) {
            Eigen::AngleAxisf angle(adw_animation_get_value(turn.get()), Vec::UnitZ());
            transform = Eigen::Translation3f(part.position) * angle * Eigen::Translation3f(-part.position) * transform;
        }
        if (int(i) == moving || (moving >= 0 && plate.includes(moving) && plate.includes(i)))
            transform.pretranslate(displacement);
        glUniformMatrix4fv(model, 1, GL_FALSE, transform.data());
        int start = first;
        for (auto& volume : part.volumes) {
            Vec ink = color;
            if (part.printable) {
                if (volume.slot)
                    ink = slot_tint(colors, volume.slot);
                if (volume.role == Role::Negative)
                    ink = Vec(.94, .24, .25);
                if (volume.role == Role::Modifier)
                    ink = Vec(1, .8, .25);
                if (volume.role == Role::Enforce)
                    ink = Vec(.1, .8, .42);
                if (volume.role == Role::Block)
                    ink = Vec(.68, .4, .92);
            }
            glUniform3fv(filament, 1, ink.data());
            glDrawArrays(GL_TRIANGLES, start, volume.triangles * 3);
            start += volume.triangles * 3;
        }
        if (part.volumes.empty()) {
            glUniform3fv(filament, 1, color.data());
            glDrawArrays(GL_TRIANGLES, first, part.mesh->size());
        }
        if (!part.facets.empty()) {
            glDepthFunc(GL_LEQUAL);
            struct Batch
            {
                std::vector<GLint>   offsets;
                std::vector<GLsizei> counts;
            };
            std::map<Paint, Batch> batches;
            for (auto& [face, s] : part.facets) {
                if (s == Paint{})
                    continue;
                auto& batch  = batches[s];
                int   offset = first + 3 * face;
                if (!batch.offsets.empty() && batch.offsets.back() + batch.counts.back() == offset)
                    batch.counts.back() += 3;
                else {
                    batch.offsets.push_back(offset);
                    batch.counts.push_back(3);
                }
            }
            for (auto& [s, batch] : batches) {
                Vec ink = s[0] ? slot_tint(colors, s[0]) : s[1] ? Vec(.1, .8, .42) : s[2] ? Vec(.94, .38, .85) : Vec(1, .82, .22);
                if (s[1] == 2 || s[2] == 2 || s[3] == 2)
                    ink = Vec(1, .16, .17);
                glUniform3fv(filament, 1, ink.data());
                glMultiDrawArrays(GL_TRIANGLES, batch.offsets.data(), batch.counts.data(), batch.offsets.size());
            }
            glDepthFunc(GL_LESS);
        }
        first += part.mesh->size();
    }
}

void Viewport::draw_paths(const Eigen::Matrix4f& matrix)
{
    size_t low   = isolate ? number : std::min(start_layer, number);
    size_t first = low > 1 ? result->layers[low - 2].end : 0;
    size_t end   = result->layers[number - 1].end;
    if (move_limit)
        end = std::min(end, move_limit);
    if (end < first)
        return;
    size_t count = end - first;
    if (markers && !marker_ranges.empty()) {
        auto a = std::lower_bound(marker_ranges.begin(), marker_ranges.end(), std::make_pair(low, size_t(0)));
        auto b = std::upper_bound(marker_ranges.begin(), marker_ranges.end(), std::make_pair(number, end));
        bind_vertices(marker_vbo);
        glDrawArrays(GL_LINES, 2 * (a - marker_ranges.begin()), 2 * (b - a));
    }
    glUseProgram(path_shader);
    glUniformMatrix4fv(glGetUniformLocation(path_shader, "camera"), 1, GL_FALSE, matrix.data());
    glBindVertexArray(path_vao);
    glBindBuffer(GL_ARRAY_BUFFER, path_vbo);
    auto offset = [first](size_t n) { return reinterpret_cast<void*>(first * sizeof(Strand) + n); };
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Strand), offset(offsetof(Strand, start)));
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(Strand), offset(offsetof(Strand, end)));
    glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, sizeof(Strand), offset(offsetof(Strand, tint)));
    glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, sizeof(Strand), offset(offsetof(Strand, width)));
    for (unsigned i = 0; i < 4; i++) {
        glEnableVertexAttribArray(i);
        glVertexAttribDivisor(i, 1);
    }
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 10, count);
}

void Viewport::resize(int w, int h)
{
    if (width == w && height == h)
        return;
    width  = w;
    height = h;
    glBindRenderbuffer(GL_RENDERBUFFER, color_buffer);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, 4, GL_RGBA8, w, h);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color_buffer);
    glBindRenderbuffer(GL_RENDERBUFFER, depth_buffer);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, 4, GL_DEPTH_COMPONENT24, w, h);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth_buffer);
    glBindRenderbuffer(GL_RENDERBUFFER, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("Unable to create the 3D view.");
}

void Viewport::bind_vertices(unsigned buffer)
{
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), nullptr);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void*>(sizeof(Vec)));
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
}

void Viewport::render()
{
    if (!shader) {
        shader = program(mesh_vertex, solid_fragment);
        glGenVertexArrays(1, &vao);
        glGenBuffers(1, &vbo);
        path_shader = program(path_vertex, solid_fragment);
        glGenVertexArrays(1, &path_vao);
        glGenBuffers(1, &marker_vbo);
        glGenBuffers(1, &path_vbo);
        glGenFramebuffers(1, &framebuffer);
        glGenRenderbuffers(1, &color_buffer);
        glGenRenderbuffers(1, &depth_buffer);
    }
    GLint target = 0, viewport[4];
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &target);
    glGetIntegerv(GL_VIEWPORT, viewport);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    resize(viewport[2], viewport[3]);
    glEnable(GL_MULTISAMPLE);
    glBindVertexArray(vao);
    bool dark = adw_style_manager_get_dark(adw_style_manager_get_default());
    if (dark)
        glClearColor(.33, .33, .355, 1);
    else
        glClearColor(.92, .93, .95, 1);
    glEnable(GL_DEPTH_TEST);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    auto matrix = camera();
    glUseProgram(shader);
    glUniformMatrix4fv(glGetUniformLocation(shader, "camera"), 1, GL_FALSE, matrix.data());
    glUniform1i(glGetUniformLocation(shader, "lit"), GL_FALSE);
    if (!model_only)
        draw_bed(matrix);
    bind_vertices(vbo);
    if (dirty)
        upload();
    if (!result)
        draw_models();
    else if (number)
        draw_paths(matrix);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, target);
    glBlitFramebuffer(0, 0, width, height, 0, 0, width, height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, target);
    glBindVertexArray(0);
    glUseProgram(0);
    glDisable(GL_DEPTH_TEST);
}
} // namespace SlicerKlein::Gnome
