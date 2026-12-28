#include "Viewport.hpp"
#include <epoxy/gl.h>
#include <algorithm>
#include <cmath>
#include <stdexcept>
#define NANOSVGRAST_IMPLEMENTATION
#include <nanosvg/nanosvgrast.h>

namespace Slic3r::Gnome {
using namespace App;
namespace {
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
    if (epoxy_has_gl_extension("GL_EXT_texture_filter_anisotropic")) {
        GLfloat maximum;
        glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &maximum);
        glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, std::min(maximum, 4.f));
    }
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    glGenerateMipmap(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, 0);
    return texture;
}
} // namespace

void Viewport::upload_bed()
{
    const Vec           surface(.255f, .255f, .283f);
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
                Vec offset(x / 2, y / 2, -.5f - sheet.max().z());
                sheet.translate(offset);
                buffer.reserve(mesh->size());
                for (size_t i = 0; i < mesh->size(); i += 3) {
                    const auto& v      = (*mesh)[i];
                    Vec         normal = ((*mesh)[i + 1] - v).cross((*mesh)[i + 2] - v).normalized();
                    Vec         tint   = surface * (.55f + .45f * std::max(normal.z(), 0.f));
                    for (size_t j = i; j < i + 3; ++j)
                        buffer.push_back({(*mesh)[j] + offset, tint});
                }
            }
        } catch (const std::runtime_error& error) {
            g_debug("Cannot display build plate model: %s", error.what());
        }
    }
    if (buffer.empty()) {
        // A missing cosmetic asset must never prevent preparing or inspecting a job.
        Vec a(0, 0, -.5f), b(x, 0, -.5f), c(x, y, -.5f), d(0, y, -.5f), thickness(0, 0, 3);
        sheet     = Bounds(a, c);
        auto quad = [&](Vec a, Vec b, Vec c, Vec d, Vec color) {
            for (auto& v : {a, b, c, a, c, d})
                buffer.push_back({v, color});
        };
        quad(a, b, c, d, surface);
        quad(a, b, b - thickness, a - thickness, surface * .55f);
        quad(b, c, c - thickness, b - thickness, surface * .65f);
        quad(c, d, d - thickness, c - thickness, surface * .55f);
        quad(d, a, a - thickness, d - thickness, surface * .65f);
    }
    bed_vertices = int(buffer.size());
    glDeleteTextures(1, &bed_texture);
    bed_texture = load_artwork(assets.texture);
    // Images start at the back left. Include the rim and tabs in the mapping,
    // but draw the grid only inside the printer's actual XY limits.
    glUniform4f(glGetUniformLocation(shader, "bed_mapping"), sheet.min().x(), sheet.max().y(), 1 / sheet.sizes().x(),
                -1 / sheet.sizes().y());
    auto line = [&](Vec a, Vec b, Vec color) {
        buffer.push_back({a, color});
        buffer.push_back({b, color});
    };
    const Vec grid(.31f, .31f, .344f), major(.36f, .36f, .395f);
    for (int i = 0; i < x; i += 10)
        line({float(i), 0, -.3f}, {float(i), y, -.3f}, i % 50 ? grid : major);
    for (int i = 0; i < y; i += 10)
        line({0, float(i), -.3f}, {x, float(i), -.3f}, i % 50 ? grid : major);
    line({x, 0, -.3f}, {x, y, -.3f}, major);
    line({0, y, -.3f}, {x, y, -.3f}, major);
    grid_vertices = int(buffer.size()) - bed_vertices;
    line({0, 0, 0}, {axis_length, 0, 0}, {.95, .28, .23});
    line({0, 0, 0}, {0, axis_length, 0}, {.15, .72, .47});
    line({0, 0, 0}, {0, 0, axis_length}, {.2, .53, .98});
    glBufferData(GL_ARRAY_BUFFER, buffer.size() * sizeof(Vertex), buffer.data(), GL_STATIC_DRAW);
    bed_dirty = false;
}

void Viewport::draw_bed()
{
    if (!bed_vbo)
        glGenBuffers(1, &bed_vbo);
    bind_vertices(bed_vbo);
    glActiveTexture(GL_TEXTURE0);
    if (bed_dirty)
        upload_bed();
    bool above    = pitch <= M_PI_2;
    auto textured = glGetUniformLocation(shader, "textured");
    glUniform1i(textured, above && bed_texture);
    glBindTexture(GL_TEXTURE_2D, bed_texture);
    if (above)
        glDrawArrays(GL_TRIANGLES, 0, bed_vertices);
    // Sample the decal on the grid too, so grid lines don't cross out lettering.
    glDrawArrays(GL_LINES, bed_vertices, grid_vertices);
    glBindTexture(GL_TEXTURE_2D, 0);
    glUniform1i(textured, GL_FALSE);
    glDrawArrays(GL_LINES, bed_vertices + grid_vertices, 6);
}
} // namespace Slic3r::Gnome
