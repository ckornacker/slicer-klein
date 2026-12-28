// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "Viewport.hpp"
#include <epoxy/gl.h>
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <nanosvgrast.h>

namespace SlicerKlein::Gnome {
using namespace App;
namespace {
const char* plate_vertex   = R"(#version 330 core
layout(location = 0) in vec3 position;
layout(location = 1) in vec3 normal;
uniform mat4 camera;
out vec3 world;
flat out vec3 face;
void main() {
    world = position;
    face = normal;
    gl_Position = camera * vec4(position, 1.0);
}
)";
const char* plate_fragment = R"(#version 330 core
in vec3 world;
flat in vec3 face;
uniform int pass; // 0 sheet, 1 grid, 2 artwork
uniform bool underside;
uniform vec2 printable;
uniform vec4 mapping;
uniform sampler2D artwork;
uniform float scale;
out vec4 pixel;

// Distance to each family of lines in framebuffer pixels. Fade lines as their
// spacing approaches the pixel footprint, independently for X and Y.
float lines(vec2 mm, vec2 footprint, float spacing, float width) {
    vec2 nearest = abs(mm - spacing * round(mm / spacing));
    vec2 coverage = clamp(0.5 + 0.5 * width * scale - nearest / footprint, 0.0, 1.0);
    coverage *= smoothstep(vec2(2.0), vec2(5.0), spacing / footprint);
    return max(coverage.x, coverage.y);
}
void main() {
    if (pass == 0) {
        // A matte top with directional light on the bevel and the exposed edge.
        float light = 0.58 + 0.42 * max(0.0, face.z) + dot(face.xy, vec2(-0.15, 0.22));
        pixel = vec4(vec3(.24, .24, .267) * light, 1.0);
        return;
    }
    if (face.z < .99)
        discard;
    if (pass == 2) {
        pixel = texture(artwork, (world.xy - mapping.xy) * mapping.zw);
        return;
    }
    vec2 mm = world.xy;
    vec2 dx = dFdx(mm), dy = dFdy(mm);
    vec2 footprint = max(sqrt(dx * dx + dy * dy), vec2(1e-5));
    float minor = lines(mm, footprint, 10.0, 1.0);
    float major = lines(mm, footprint, 50.0, 1.8);
    vec2 edge = min(mm, printable - mm) / footprint;
    float rim = min(edge.x, edge.y);
    float border = clamp(.5 + .75 * scale - abs(rim), 0.0, 1.0);
    float alpha = max(.13 * minor, .19 * major) * clamp(rim + .5, 0.0, 1.0);
    alpha = max(alpha, .28 * border);
    if (underside)
        alpha *= 2.2;
    pixel = vec4(vec3(.68, .69, .76) * alpha, alpha);
}
)";

// Like the upstream GLTexture, rasterize SVGs with NanoSVG. Filter premultiplied
// colors so thin lettering stays legible when the whole plate fits in the view.
unsigned load_artwork(const fs::path& path)
{
    constexpr int              limit = 2048;
    int                        width, height;
    std::vector<unsigned char> pixels;
    if (path.extension() == ".svg") {
        std::unique_ptr<NSVGimage, decltype(&nsvgDelete)> image(nsvgParseFromFile(path.c_str(), "px", 96), nsvgDelete);
        if (!image || !image->shapes || !(image->width > 0 && image->height > 0) || !std::isfinite(image->width + image->height))
            return 0;
        std::unique_ptr<NSVGrasterizer, decltype(&nsvgDeleteRasterizer)> raster(nsvgCreateRasterizer(), nsvgDeleteRasterizer);
        if (!raster)
            return 0;
        float scale = limit / std::max(image->width, image->height);
        width       = std::max(1, int(std::round(image->width * scale)));
        height      = std::max(1, int(std::round(image->height * scale)));
        pixels.resize(width * height * 4);
        nsvgRasterize(raster.get(), image.get(), 0, 0, scale, pixels.data(), width, height, width * 4);
        for (size_t i = 0; i < pixels.size(); i += 4)
            for (size_t channel = i; channel < i + 3; ++channel)
                pixels[channel] = (pixels[channel] * pixels[i + 3] + 127) / 255;
    } else if (path.extension() == ".png") {
        g_autoptr(GdkTexture) image = gdk_texture_new_from_filename(path.c_str(), nullptr);
        if (!image)
            return 0;
        width  = gdk_texture_get_width(image);
        height = gdk_texture_get_height(image);
        if (width > limit || height > limit)
            return 0;
        pixels.resize(width * height * 4);
        g_autoptr(GdkTextureDownloader) download = gdk_texture_downloader_new(image);
        gdk_texture_downloader_set_format(download, GDK_MEMORY_R8G8B8A8_PREMULTIPLIED);
        gdk_texture_downloader_download_into(download, pixels.data(), width * 4);
    } else
        return 0;

    unsigned texture;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    if (epoxy_gl_version() >= 46 || epoxy_has_gl_extension("GL_ARB_texture_filter_anisotropic") ||
        epoxy_has_gl_extension("GL_EXT_texture_filter_anisotropic")) {
        GLfloat maximum;
        glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &maximum);
        glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, maximum);
    }
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    glGenerateMipmap(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, 0);
    return texture;
}
} // namespace

void Viewport::upload_bed()
{
    // A small depth bias keeps the sheet clear of Z=0 without a visible gap in side views.
    constexpr float     surface_z = -.01f;
    const float         x = bed.x(), y = bed.y();
    std::vector<Vertex> buffer;
    Bounds              sheet;
    if (assets.model.extension() == ".stl") {
        try {
            // The STL origin denotes the center of the printable area. Centering
            // the bounding box instead would shift the plate by half its handle.
            auto mesh = load_mesh(assets.model).mesh;
            for (auto& v : *mesh)
                sheet.extend(v);
            if (sheet.sizes().x() > 0 && sheet.sizes().y() > 0) {
                Vec offset(x / 2, y / 2, surface_z - sheet.max().z());
                sheet.translate(offset);
                buffer.reserve(mesh->size());
                for (size_t i = 0; i < mesh->size(); i += 3) {
                    const auto& v      = (*mesh)[i];
                    Vec         normal = ((*mesh)[i + 1] - v).cross((*mesh)[i + 2] - v).normalized();
                    for (size_t j = i; j < i + 3; ++j)
                        buffer.push_back({(*mesh)[j] + offset, normal});
                }
            }
        } catch (const std::runtime_error& error) {
            g_debug("Cannot display build plate model: %s", error.what());
        }
    }
    if (buffer.empty()) {
        // A missing cosmetic asset must never prevent preparing or inspecting a job.
        Vec a(0, 0, surface_z), b(x, 0, surface_z), c(x, y, surface_z), d(0, y, surface_z), thickness(0, 0, 3);
        sheet     = Bounds(a, c);
        auto quad = [&](Vec a, Vec b, Vec c, Vec d, Vec normal) {
            for (auto& v : {a, b, c, a, c, d})
                buffer.push_back({v, normal});
        };
        quad(a, b, c, d, Vec::UnitZ());
        quad(a, b, b - thickness, a - thickness, -Vec::UnitY());
        quad(b, c, c - thickness, b - thickness, Vec::UnitX());
        quad(c, d, d - thickness, c - thickness, Vec::UnitY());
        quad(d, a, a - thickness, d - thickness, -Vec::UnitX());
    }
    bed_vertices = int(buffer.size());
    glDeleteTextures(1, &bed_texture);
    bed_texture = load_artwork(assets.texture);
    // Images start at the back left. Include the rim and tabs in the mapping,
    // but draw the grid only inside the printer's actual XY limits.
    glUniform2f(glGetUniformLocation(bed_shader, "printable"), x, y);
    glUniform4f(glGetUniformLocation(bed_shader, "mapping"), sheet.min().x(), sheet.max().y(), 1 / sheet.sizes().x(),
                -1 / sheet.sizes().y());
    auto line = [&](Vec a, Vec b, Vec color) {
        buffer.push_back({a, color});
        buffer.push_back({b, color});
    };
    line({0, 0, 0}, {axis_length, 0, 0}, {.95, .28, .23});
    line({0, 0, 0}, {0, axis_length, 0}, {.15, .72, .47});
    line({0, 0, 0}, {0, 0, axis_length}, {.2, .53, .98});
    glBufferData(GL_ARRAY_BUFFER, buffer.size() * sizeof(Vertex), buffer.data(), GL_STATIC_DRAW);
    bed_dirty = false;
}

void Viewport::draw_bed(const Eigen::Matrix4f& matrix)
{
    if (!bed_shader)
        bed_shader = program(plate_vertex, plate_fragment);
    glUseProgram(bed_shader);
    if (!bed_vbo)
        glGenBuffers(1, &bed_vbo);
    bind_vertices(bed_vbo);
    glActiveTexture(GL_TEXTURE0);
    if (bed_dirty)
        upload_bed();
    glUniformMatrix4fv(glGetUniformLocation(bed_shader, "camera"), 1, GL_FALSE, matrix.data());
    glUniform1f(glGetUniformLocation(bed_shader, "scale"), float(width) / std::max(1, gtk_widget_get_width(GTK_WIDGET(area))));
    enum Pass { Sheet, Grid, Artwork };
    auto pass_location = glGetUniformLocation(bed_shader, "pass");
    auto draw          = [&](Pass pass) {
        glUniform1i(pass_location, pass);
        glDrawArrays(GL_TRIANGLES, 0, bed_vertices);
    };
    bool above = pitch <= float(M_PI_2);
    glUniform1i(glGetUniformLocation(bed_shader, "underside"), !above);
    if (above)
        draw(Sheet);

    // Reuse the exact sheet triangles so the grid and decal meet the rim
    // without parallax or z-fighting. Only the grid is visible from below.
    glDepthMask(GL_FALSE);
    glDepthFunc(GL_LEQUAL);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    draw(Grid);
    if (above && bed_texture) {
        glBindTexture(GL_TEXTURE_2D, bed_texture);
        draw(Artwork);
        glBindTexture(GL_TEXTURE_2D, 0);
    }
    glDisable(GL_BLEND);
    glDepthFunc(GL_LESS);
    glDepthMask(GL_TRUE);

    // The last six vertices are the unlit XYZ axes.
    glUseProgram(shader);
    glDrawArrays(GL_LINES, bed_vertices, 6);
}
} // namespace SlicerKlein::Gnome
