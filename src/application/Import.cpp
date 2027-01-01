// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "Geometry.hpp"
#include "Process.hpp"
#include <archive.h>
#include <archive_entry.h>
#include <gio/gio.h>
#include <glib/gi18n.h>
#include <libxml/parser.h>
#include <fstream>
#include <algorithm>
#include <stdexcept>
namespace SlicerKlein::App {
namespace {
struct Temp
{
    fs::path path;
    Temp()
    {
        g_autofree char* dir = g_dir_make_tmp("slicer-klein-import-XXXXXX", nullptr);
        if (!dir)
            throw std::runtime_error("Cannot create the import directory.");
        path = dir;
    }
    ~Temp()
    {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};
std::string suffix(const fs::path& path)
{
    std::string ext = path.extension();
    for (char& c : ext)
        c = g_ascii_tolower(c);
    return ext;
}
bool     named(xmlNode* n, const char* key) { return n && n->type == XML_ELEMENT_NODE && xmlStrEqual(n->name, BAD_CAST key); }
xmlNode* child(xmlNode* n, const char* key)
{
    for (auto it = n->children; it; it = it->next)
        if (named(it, key))
            return it;
    throw std::runtime_error("Missing field in AMF geometry.");
}
std::string value(xmlNode* n, const char* key)
{
    auto raw = xmlNodeGetContent(child(n, key));
    if (!raw)
        throw std::runtime_error("Missing AMF value.");
    std::string text(reinterpret_cast<char*>(raw));
    xmlFree(raw);
    return text;
}
std::vector<Part> amf(const fs::path& path)
{
    std::unique_ptr<xmlDoc, decltype(&xmlFreeDoc)> doc(xmlReadFile(path.c_str(), nullptr, XML_PARSE_NONET | XML_PARSE_NOBLANKS), xmlFreeDoc);
    if (!doc || doc->intSubset || doc->extSubset || !named(xmlDocGetRootElement(doc.get()), "amf"))
        throw std::runtime_error("Unsupported AMF.");
    auto        root = xmlDocGetRootElement(doc.get());
    auto        raw  = xmlGetProp(root, BAD_CAST "unit");
    std::string unit = raw ? reinterpret_cast<char*>(raw) : "millimeter";
    xmlFree(raw);
    const std::map<std::string, float> units = {{"millimeter", 1}, {"meter", 1000}, {"inch", 25.4}, {"micron", .001}, {"feet", 304.8}};
    if (!units.count(unit))
        throw std::runtime_error("Unsupported AMF units.");
    std::vector<Part> result;
    size_t            count = 0;
    for (auto o = root->children; o; o = o->next)
        if (named(o, "object")) {
            auto m = child(o, "mesh");
            Mesh v;
            for (auto n = child(m, "vertices")->children; n; n = n->next)
                if (named(n, "vertex")) {
                    auto pt = child(n, "coordinates");
                    Vec  pos(std::stof(value(pt, "x")), std::stof(value(pt, "y")), std::stof(value(pt, "z")));
                    pos *= units.at(unit);
                    if (!pos.allFinite() || pos.cwiseAbs().maxCoeff() > 1e7)
                        throw std::runtime_error("Invalid AMF coordinates.");
                    v.push_back(pos);
                }
            auto mesh = std::make_shared<Mesh>();
            for (auto volume = m->children; volume; volume = volume->next)
                if (named(volume, "volume"))
                    for (auto n = volume->children; n; n = n->next)
                        if (named(n, "triangle")) {
                            if (++count > 5000000)
                                throw std::runtime_error("Too many triangles.");
                            for (auto key : {"v1", "v2", "v3"})
                                mesh->push_back(v.at(std::stoul(value(n, key))));
                        }
            if (!mesh->empty())
                result.emplace_back(display_name(path.filename()), mesh);
        }
    if (result.empty())
        throw std::runtime_error("Empty AMF.");
    return result;
}
} // namespace
std::vector<Part> import_models(const fs::path& path)
{
    if (fs::file_size(path) > 512 * 1024 * 1024)
        throw std::runtime_error("The file exceeds the 512 MiB import limit.");
    auto ext = suffix(path);
    if (ext == ".obj" || ext == ".stl")
        return {load_mesh(path)};
    if (ext == ".svg" || ext == ".amf") {
        auto parts = ext == ".svg" ? std::vector<Part>{svg_model(path)} : amf(path);
        if (parts.size() == 1)
            parts.front().source = path;
        return parts;
    }
    Temp temp;
    if (ext == ".step" || ext == ".stp") {
#ifdef KLEIN_NO_STEP
        throw std::runtime_error(_("This version of Slicer Klein can’t open STEP files. Choose an STL, OBJ or 3MF file."));
#else
        auto output = temp.path / "mesh.stl";
        auto helper = program_directory() / "slicer-klein-step";
        if (!g_file_test(helper.c_str(), G_FILE_TEST_IS_EXECUTABLE))
            throw std::runtime_error(_("Install the slicer-klein-step package to import STEP and STP files."));
        g_autoptr(GError) err = nullptr;
        g_autoptr(GSubprocess)
            proc = g_subprocess_new(G_SUBPROCESS_FLAGS_NONE, &err, helper.c_str(), fs::absolute(path).c_str(), output.c_str(), nullptr);
        if (!proc || !g_subprocess_wait_check(proc, nullptr, &err))
            throw std::runtime_error(_("Could not convert this STEP file. Check the CAD model and slicer-klein-step installation."));
        auto p   = load_mesh(output);
        p.source = path;
        p.name   = display_name(path.filename());
        return {p};
#endif
    }
    if (ext != ".zip")
        throw std::runtime_error("Choose a supported model, 3MF project or G-code file.");
    std::unique_ptr<archive, decltype(&archive_read_free)> a(archive_read_new(), archive_read_free);
    archive_read_support_format_zip(a.get());
    if (archive_read_open_filename(a.get(), path.c_str(), 65536) != ARCHIVE_OK)
        throw std::runtime_error("Cannot open ZIP archive.");
    std::vector<Part> result;
    archive_entry*    entry;
    size_t            budget = 256 * 1024 * 1024, vertices = 0;
    int               status;
    while ((status = archive_read_next_header(a.get(), &entry)) == ARCHIVE_OK) {
        if (!archive_entry_pathname(entry) || archive_entry_filetype(entry) != AE_IFREG)
            continue;
        fs::path name = fs::path(archive_entry_pathname(entry)).filename();
        auto     type = suffix(name);
        if (type != ".stl" && type != ".obj" && type != ".amf" && type != ".svg" && type != ".step" && type != ".stp")
            continue;
        auto size = archive_entry_size(entry);
        if (size < 0 || size_t(size) > budget || result.size() >= 256)
            throw std::runtime_error("Model archive exceeds the import limit.");
        budget -= size;
        auto        file = temp.path / ("input" + type);
        std::string bytes(size, '\0');
        if (archive_read_data(a.get(), bytes.data(), size) != size)
            throw std::runtime_error("Incomplete ZIP entry.");
        std::ofstream out(file, std::ios::binary);
        out.exceptions(std::ios::badbit | std::ios::failbit);
        out << bytes;
        out.close();
        for (auto& part : import_models(file)) {
            vertices += part.mesh->size();
            if (vertices > 15000000)
                throw std::runtime_error("Too many triangles.");
            part.name = display_name(name);
            part.source.clear();
            result.push_back(std::move(part));
        }
    }
    if (status != ARCHIVE_EOF || result.empty())
        throw std::runtime_error("No readable models in this archive.");
    return result;
}
} // namespace SlicerKlein::App
