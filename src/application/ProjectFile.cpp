// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "Workspace.hpp"
#include "AtomicFile.hpp"
#include "Geometry.hpp"
#include "ParseNumber.hpp"
#include "Profiles.hpp"
#include <archive.h>
#include <archive_entry.h>
#include <glib/gi18n.h>
#include <libxml/parser.h>
#include <libxml/xmlreader.h>
#include <nlohmann/json.hpp>
#include <fstream>
#include <iomanip>
#include <limits>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>

namespace SlicerKlein::App {
namespace {
using Json                           = nlohmann::json;
using Files                          = std::map<std::string, std::string>;
constexpr char        model_path[]   = "3D/3dmodel.model";
constexpr char        curve_path[]   = "Metadata/layer_heights_profile.txt";
constexpr char        config_path[]  = "Metadata/model_settings.config";
constexpr char        actions_path[] = "Metadata/custom_gcode_per_layer.xml";
constexpr char        ranges_path[]  = "Metadata/layer_config_ranges.xml";
constexpr const char* roles[]        = {"normal_part", "negative_part", "modifier_part", "support_enforcer", "support_blocker"};
Role                  read_role(const std::string& value)
{
    if (value.empty())
        return Role::Solid;
    for (unsigned i = 0; i < std::size(roles); ++i)
        if (roles[i] == value)
            return Role(i);
    throw std::runtime_error("Unsupported 3MF part type: " + value);
}
// Anycubic Slicer Next and Bambu Studio read and write painting with these names.
constexpr const char* annotations[] = {"paint_color", "paint_supports", "paint_seam", "paint_fuzzy_skin"};
std::string           paint_code(unsigned n)
{
    if (n > 8)
        throw std::runtime_error("Unsupported paint value.");
    return n < 3 ? std::to_string(n * 4) : std::to_string(n - 3) + "C";
}
std::string xml_text(const std::string& value)
{
    auto escaped = xmlEncodeSpecialChars(nullptr, BAD_CAST value.c_str());
    if (!escaped)
        throw std::runtime_error("Invalid model name.");
    std::string text(reinterpret_cast<const char*>(escaped));
    xmlFree(escaped);
    // Attribute whitespace would otherwise be folded to spaces on import.
    for (size_t i = 0; (i = text.find_first_of("\n\t", i)) != text.npos; ++i)
        text.replace(i, 1, text[i] == '\n' ? "&#10;" : "&#9;");
    return text;
}
constexpr char settings_path[] = "Metadata/project_settings.config";
// Only the information missing from the vendor files and commands that need review.
constexpr char   project_path[] = "Metadata/slicer-klein.json";
constexpr size_t metadata_limit = 4 * 1024 * 1024;
constexpr size_t archive_limit  = 256 * 1024 * 1024;

void add(archive* a, const char* name, const std::string& text)
{
    std::unique_ptr<archive_entry, decltype(&archive_entry_free)> entry(archive_entry_new(), archive_entry_free);
    archive_entry_set_pathname(entry.get(), name);
    archive_entry_set_filetype(entry.get(), AE_IFREG);
    archive_entry_set_perm(entry.get(), 0644);
    archive_entry_set_size(entry.get(), text.size());
    if (archive_write_header(a, entry.get()) != ARCHIVE_OK || archive_write_data(a, text.data(), text.size()) != ssize_t(text.size()))
        throw std::runtime_error("Could not write 3MF data.");
}

bool        is(xmlNode* node, const char* name) { return node->type == XML_ELEMENT_NODE && xmlStrEqual(node->name, BAD_CAST name); }
std::string attr(xmlNode* node, const char* key, std::string default_value = {})
{
    xmlChar* text = xmlGetProp(node, BAD_CAST key);
    if (!text)
        return default_value;
    std::string value(reinterpret_cast<char*>(text));
    xmlFree(text);
    return value;
}

struct Reference
{
    std::string     file, id;
    Eigen::Affine3f transform = Eigen::Affine3f::Identity();
    bool            printable = true;
};
Reference reference(xmlNode* node, const std::string& file)
{
    Reference ref{attr(node, "path", file), attr(node, "objectid")};
    if (!ref.file.empty() && ref.file.front() == '/')
        ref.file.erase(0, 1);
    auto encoded = attr(node, "transform");
    if (!encoded.empty()) {
        std::istringstream input(encoded);
        input.imbue(std::locale::classic());
        for (int c = 0; c < 4; ++c)
            for (int r = 0; r < 3; ++r)
                if (!(input >> ref.transform.matrix()(r, c)))
                    throw std::runtime_error("Invalid 3MF transform.");
    }
    ref.printable = attr(node, "printable") != "0";
    return ref;
}

struct Object
{
    Mesh                      mesh;
    std::vector<Reference>    components;
    std::string               name;
    std::map<unsigned, Paint> facets;
};
using Objects = std::map<std::pair<std::string, std::string>, Object>;

template<class T> bool mesh_number(xmlNode* node, const char* key, T& value)
{
    auto text  = attr(node, key);
    auto first = text.data();
    auto last  = first + text.size();
    // XML numbers can have surrounding whitespace and a leading plus.
    while (first != last && g_ascii_isspace(*first))
        ++first;
    while (last != first && g_ascii_isspace(last[-1]))
        --last;
    if (last - first > 1 && *first == '+' && first[1] != '-')
        ++first;
    auto parsed = parse_number(first, last, value);
    return parsed.ec == std::errc{} && parsed.ptr == last;
}

void read_triangle(xmlNode* node, const Mesh& vertices, Object& obj)
{
    Paint paint{};
    for (unsigned i = 0; i < 4; i++) {
        auto code = attr(node, annotations[i]);
        if (!code.empty())
            for (unsigned j = 1; j <= (i ? 2u : 8u); ++j)
                if (paint_code(j) == code)
                    paint[i] = j;
    }
    if (paint != Paint{})
        obj.facets[obj.mesh.size() / 3] = paint;
    for (auto key : {"v1", "v2", "v3"}) {
        size_t index;
        if (!mesh_number(node, key, index) || index >= vertices.size())
            throw std::runtime_error(_("Invalid vertex index in a 3MF triangle."));
        obj.mesh.push_back(vertices[index]);
    }
}

// Feed the decompressor directly to libxml. A tree with three attributes per
// vertex and triangle can take gigabytes even for a modest compressed model.
void read_model(archive* a, const std::string& file, size_t size, Objects& objects, std::vector<Reference>& build)
{
    struct Input
    {
        archive* source;
        size_t   remaining;
    } input{a, size};
    auto read = [](void* data, char* buffer, int length) -> int {
        auto& in = *static_cast<Input*>(data);
        auto  n  = archive_read_data(in.source, buffer, length);
        if (n < 0 || size_t(n) > in.remaining)
            return -1;
        in.remaining -= n;
        return int(n);
    };
    constexpr int options = XML_PARSE_NONET | XML_PARSE_NOBLANKS | XML_PARSE_NOERROR | XML_PARSE_NOWARNING;
    std::unique_ptr<xmlTextReader, decltype(&xmlFreeTextReader)> reader(xmlReaderForIO(read, nullptr, &input, nullptr, nullptr, options),
                                                                        xmlFreeTextReader);
    if (!reader)
        throw std::runtime_error("Unsupported 3MF XML.");

    Object* object = nullptr;
    Mesh    vertices;
    int     status;
    while ((status = xmlTextReaderRead(reader.get())) == 1) {
        auto type = xmlTextReaderNodeType(reader.get());
        if (type == XML_READER_TYPE_DOCUMENT_TYPE)
            throw std::runtime_error("Unsupported 3MF XML.");
        if (type != XML_READER_TYPE_ELEMENT)
            continue;
        // The current node and its ancestors are borrowed until the next read.
        auto node  = xmlTextReaderCurrentNode(reader.get());
        auto depth = xmlTextReaderDepth(reader.get());
        if (depth == 0 && attr(node, "unit", "millimeter") != "millimeter")
            throw std::runtime_error("Only millimetre 3MF projects are supported.");
        if (depth == 2) {
            object = nullptr;
            if (is(node->parent, "build") && file == model_path && is(node, "item"))
                build.push_back(reference(node, file));
            if (is(node->parent, "resources") && is(node, "object")) {
                object       = &objects[{file, attr(node, "id")}];
                object->name = attr(node, "name");
                vertices.clear();
            }
        } else if (object && depth == 4 && is(node->parent, "components") && is(node, "component"))
            object->components.push_back(reference(node, file));
        else if (object && depth == 5 && is(node->parent->parent, "mesh")) {
            if (is(node->parent, "vertices") && is(node, "vertex")) {
                Vec v;
                if (!mesh_number(node, "x", v.x()) || !mesh_number(node, "y", v.y()) || !mesh_number(node, "z", v.z()) || !v.allFinite())
                    throw std::runtime_error(_("Invalid vertex coordinate in the 3MF model."));
                vertices.push_back(v);
            }
            if (is(node->parent, "triangles") && is(node, "triangle"))
                read_triangle(node, vertices, *object);
        }
    }
    if (status < 0 || input.remaining)
        throw std::runtime_error("Unsupported 3MF XML.");
}

Files read_archive(const fs::path& path, Objects& objects, std::vector<Reference>& build)
{
    std::unique_ptr<archive, decltype(&archive_read_free)> reader(archive_read_new(), archive_read_free);
    auto                                                   a = reader.get();
    archive_read_support_format_zip(a);
    if (archive_read_open_filename(a, path.c_str(), 65536) != ARCHIVE_OK)
        throw std::runtime_error("Cannot open this 3MF archive.");
    Files          files;
    size_t         remaining = archive_limit;
    archive_entry* entry;
    int            status;
    while ((status = archive_read_next_header(a, &entry)) == ARCHIVE_OK) {
        const char* entry_path = archive_entry_pathname(entry);
        if (!entry_path)
            throw std::runtime_error("Missing 3MF archive entry path.");
        std::string name  = entry_path;
        bool        model = fs::path(name).extension() == ".model";
        if (name != curve_path && name != config_path && name != ranges_path && name != actions_path && name != project_path &&
            name != settings_path && !model)
            continue;
        auto size = archive_entry_size(entry);
        if (files.count(name) ||
            ((name == project_path || name == settings_path || name == actions_path) && size > la_int64_t(metadata_limit)) || size < 0 ||
            size_t(size) > remaining || files.size() >= 256)
            throw std::runtime_error("3MF project is too large.");
        remaining -= size;
        // Keep the entry name for duplicate and count checks, but only buffer metadata.
        auto& data = files[name];
        if (model) {
            read_model(a, name, size, objects, build);
            continue;
        }
        data.resize(size);
        if (archive_read_data(a, data.data(), size) != size)
            throw std::runtime_error("Incomplete 3MF archive.");
    }
    if (status != ARCHIVE_EOF || !files.count(model_path))
        throw std::runtime_error("Missing or unreadable 3MF model.");
    return files;
}

void append_mesh(const Object& obj, const Eigen::Affine3f& transform, Mesh& mesh, std::map<unsigned, Paint>& paint)
{
    if (obj.mesh.size() > 15000000 - mesh.size())
        throw std::runtime_error("Invalid or oversized 3MF mesh.");
    if (mesh.empty())
        mesh.reserve(obj.mesh.size());
    for (auto& [face, s] : obj.facets)
        paint[mesh.size() / 3 + face] = s;
    for (auto& v : obj.mesh) {
        Vec point = transform * v;
        if (!point.allFinite() || point.cwiseAbs().maxCoeff() > 1e7)
            throw std::runtime_error("Invalid or oversized 3MF mesh.");
        mesh.push_back(point);
    }
}

void resolve(const Objects& objects, const Reference& ref, Mesh& mesh, std::map<unsigned, Paint>& paint, size_t& budget, int depth = 0)
{
    if (depth > 32 || !budget--)
        throw std::runtime_error("Excessive nesting in 3MF file.");
    const auto& obj = objects.at({ref.file, ref.id});
    append_mesh(obj, ref.transform, mesh, paint);
    for (auto child : obj.components) {
        child.transform = ref.transform * child.transform;
        resolve(objects, child, mesh, paint, budget, depth + 1);
    }
}

Vec plate_offset(const Vec& bed, size_t index, size_t count)
{
    size_t columns = std::ceil(std::sqrt(count));
    return {bed.x() * 1.2f * (index % columns), -bed.y() * 1.2f * (index / columns), 0};
}

double curve_height(const Part& part, bool native)
{
    const double height = part.bounds().sizes().z();
    // A flat mesh has no Z span. Keep its curve in normalized units until it has a height.
    return native && height == 0 ? 1 : height;
}

void read_actions(Project& project, const std::string& text)
{
    std::unique_ptr<xmlDoc, decltype(&xmlFreeDoc)> doc(xmlReadMemory(text.data(), text.size(), nullptr, nullptr,
                                                                     XML_PARSE_NONET | XML_PARSE_NOBLANKS),
                                                       xmlFreeDoc);
    if (!doc || doc->intSubset || doc->extSubset || !xmlDocGetRootElement(doc.get()) ||
        !is(xmlDocGetRootElement(doc.get()), "custom_gcodes_per_layer"))
        throw std::runtime_error(_("Invalid 3MF layer actions."));
    for (auto node = xmlDocGetRootElement(doc.get())->children; node; node = node->next) {
        if (!is(node, "plate"))
            continue;
        size_t id = 0;
        for (auto n = node->children; n; n = n->next)
            if (is(n, "plate_info"))
                id = std::stoul(attr(n, "id"));
        if (!id || id > project.plates.size())
            throw std::runtime_error(_("Invalid 3MF layer actions."));
        auto& changes = project.plates[id - 1].changes;
        for (auto n = node->children; n; n = n->next) {
            if (!is(n, "layer"))
                continue;
            // Only PausePrint and ToolChange. Executable text comes exclusively from the extras.
            auto type = attr(n, "type");
            if (type == "1" || type == "2")
                changes[std::stod(attr(n, "top_z"))] = type == "1" ? 0 : std::stoul(attr(n, "extruder"));
        }
    }
}

void write_actions(std::ostream& out, const Project& project, size_t index, const std::string& pause)
{
    const auto& plate   = project.plates[index];
    auto        actions = plate.changes;
    if (project.commands_approved)
        for (auto& [z, code] : plate.custom)
            actions.emplace(z, 0);
    if (actions.empty())
        return;
    out << R"(<plate><plate_info id=")" << index + 1 << R"("/>)";
    bool tools = false;
    for (auto [z, slot] : actions) {
        bool custom = !plate.changes.count(z);
        auto code   = custom ? xml_text(plate.custom.at(z)) : "";
        // Vendor action types are PausePrint (1), ToolChange (2) and Custom (4).
        int  type  = custom ? 4 : (slot ? 2 : 1);
        auto gcode = custom ? code : (slot ? "tool_change" : pause);
        tools |= slot != 0;
        out << R"(<layer top_z=")" << z << R"(" type=")" << type << R"(" extruder=")" << (slot ? slot : 1) << R"(" color=")"
            << (slot ? xml_text(slot_color(project, slot)) : "") << R"(" extra=")" << code << R"(" gcode=")" << gcode << R"("/>)";
    }
    out << R"(<mode value=")" << (tools ? "MultiAsSingle" : "SingleExtruder") << R"("/></plate>)";
}
} // namespace

Document open_project(const fs::path& path, const Project& defaults, const Profiles* profiles)
{
    Objects                objects;
    std::vector<Reference> build;
    auto                   files = read_archive(path, objects, build);
    // A mismatch discards the whole draft. The foreign import then uses only the supplied defaults and safe settings.
    auto read = [&](const Json* extras) -> std::optional<Document> {
        bool    native = extras != nullptr;
        Project result;
        if (!native)
            result = defaults;
        result.active = 0;
        result.plates = {{display_name(path.stem()), {}, -1}};
        result.commands.clear();
        result.commands_approved = false;
        size_t budget = 10000, total = 0;
        auto   format = native ? ProjectFormat::Native : ProjectFormat::Geometry;
        if (!native) {
            if (build.empty())
                throw std::runtime_error("No printable models in this 3MF file.");
            if (profiles && files.count(settings_path) && profiles->import_settings(result, files.at(settings_path)))
                format = ProjectFormat::Presets;
        }
        std::map<std::string, Properties>                               settings;
        std::map<std::string, std::map<std::string, Volume>>            volumes;
        std::map<unsigned, std::vector<HeightRange>>                    ranges;
        std::map<unsigned, std::vector<std::pair<long double, double>>> curves;
        auto options       = format == ProjectFormat::Presets ? profiles->fields(result) : std::vector<Field>{};
        auto read_settings = [&](const Properties& values) {
            Properties accepted;
            for (auto& [key, value] : values) {
                if (!Profiles::object_field(key))
                    continue;
                auto v = value;
                if (!v.empty() && v.back() == '%')
                    v.pop_back();
                if (native ||
                    std::any_of(options.begin(), options.end(), [&v, &name = key](auto& f) { return f.key == name && f.accepts(v); }))
                    accepted[key] = v;
            }
            return accepted;
        };
        bool multi = native || (format == ProjectFormat::Presets && profiles->supports_slots(result));
        auto slot  = [&](const std::string& id, unsigned fallback) {
            if (multi && id.size() == 1 && id[0] >= '1' && id[0] <= '8')
                return unsigned(id[0] - '0');
            if (native && !id.empty())
                throw std::runtime_error("Invalid filament slot.");
            return fallback;
        };
        if ((native || !options.empty()) && files.count(ranges_path)) {
            auto&                                          text = files.at(ranges_path);
            std::unique_ptr<xmlDoc, decltype(&xmlFreeDoc)> doc(xmlReadMemory(text.data(), text.size(), nullptr, nullptr,
                                                                             XML_PARSE_NONET | XML_PARSE_NOBLANKS),
                                                               xmlFreeDoc);
            if (!doc || doc->intSubset || doc->extSubset || !xmlDocGetRootElement(doc.get()))
                throw std::runtime_error("Invalid height range settings.");
            for (auto n = xmlDocGetRootElement(doc.get())->children; n; n = n->next)
                if (is(n, "object")) {
                    auto id = std::stoul(attr(n, "id"));
                    for (auto r = n->children; r; r = r->next)
                        if (is(r, "range")) {
                            Properties values;
                            for (auto opt = r->children; opt; opt = opt->next)
                                if (is(opt, "option")) {
                                    auto value = xmlNodeGetContent(opt);
                                    if (value)
                                        values[attr(opt, "opt_key")] = reinterpret_cast<const char*>(value);
                                    xmlFree(value);
                                }
                            auto accepted = read_settings(values);
                            if (native || !accepted.empty())
                                ranges[id].push_back({std::stof(attr(r, "min_z")), std::stof(attr(r, "max_z")), accepted});
                        }
                }
        }
        if ((native || !options.empty()) && files.count(curve_path)) {
            std::istringstream input(files.at(curve_path));
            std::string        line;
            while (std::getline(input, line)) {
                if (line.empty())
                    continue;
                auto sep = line.find('|');
                if (line.rfind("object_id=", 0) != 0 || sep == line.npos)
                    throw std::runtime_error("Invalid height curve.");
                auto  id    = std::stoul(line.substr(10, sep - 10));
                auto& curve = curves[id];
                std::replace(line.begin(), line.end(), ';', ' ');
                std::istringstream points(line.substr(sep + 1));
                points.imbue(std::locale::classic());
                long double z;
                double      h;
                while (points >> z) {
                    if (!(points >> h) || z < 0 || curve.size() >= 4096 || (!curve.empty() && z < curve.back().first))
                        throw std::runtime_error("Invalid height curve point.");
                    if (!curve.empty() && z == curve.back().first)
                        curve.back().second = h;
                    else
                        curve.emplace_back(z, h);
                }
                if (!points.eof() || curve.empty())
                    throw std::runtime_error("Unreadable height curve.");
            }
        }
        std::map<std::pair<std::string, unsigned>, size_t> mapping;
        auto                                               metadata = [](xmlNode* n) {
            Properties p;
            for (auto m = n->children; m; m = m->next)
                if (is(m, "metadata"))
                    p[attr(m, "key")] = attr(m, "value");
            return p;
        };
        if (files.count(config_path)) {
            auto&                                          text = files.at(config_path);
            std::unique_ptr<xmlDoc, decltype(&xmlFreeDoc)> doc(xmlReadMemory(text.data(), text.size(), nullptr, nullptr,
                                                                             XML_PARSE_NONET | XML_PARSE_NOBLANKS),
                                                               xmlFreeDoc);
            if (!doc || doc->intSubset || doc->extSubset || !xmlDocGetRootElement(doc.get()))
                throw std::runtime_error("Invalid 3MF plate settings.");
            std::vector<Plate> plates;
            for (auto n = xmlDocGetRootElement(doc.get())->children; n; n = n->next) {
                auto values = metadata(n);
                if (is(n, "object")) {
                    auto id      = attr(n, "id");
                    settings[id] = values;
                    for (auto part = n->children; part; part = part->next)
                        if (is(part, "part")) {
                            auto data = metadata(part);
                            auto role = read_role(attr(part, "subtype"));
                            if (!native && role == Role::Modifier && read_settings(data).empty())
                                throw std::runtime_error(
                                    "This modifier has no supported settings. Open the original project in Anycubic Slicer Next.");
                            auto key = attr(part, "id");
                            if (volumes[id].count(key))
                                throw std::runtime_error("Duplicate 3MF part ID.");
                            volumes[id][key] = {data["name"], 0, role, slot(data["extruder"], 0), read_settings(data)};
                        }
                }
                if (!is(n, "plate"))
                    continue;
                if (plates.size() >= 256)
                    throw std::runtime_error("Too many plates.");
                for (auto item = n->children; item; item = item->next)
                    if (is(item, "model_instance")) {
                        auto keys = metadata(item);
                        auto id   = keys["instance_id"];
                        if (!mapping.emplace(std::make_pair(keys["object_id"], id.empty() ? 0 : std::stoul(id)), plates.size()).second)
                            throw std::runtime_error("A 3MF object instance is assigned to multiple plates.");
                    }
                auto name = values["plater_name"];
                plates.push_back({name.empty() ? "Plate " + std::to_string(plates.size() + 1) : name, {}, -1});
                auto& plate  = plates.back();
                plate.locked = values["locked"] == "true" || values["locked"] == "1";
                if (!native && options.empty())
                    continue;
                auto& bed = values["bed_type"];
                if (bed == "Textured PEI Plate" || bed == "Cool Plate" || bed == "High Temp Plate")
                    plate.bed_type = bed;
                auto& sequence = values["print_sequence"];
                if (sequence == "by layer" || sequence == "by object")
                    plate.overrides["print_sequence"] = sequence;
                auto& vase = values["spiral_mode"];
                if (vase == "0" || vase == "1" || vase == "true" || vase == "false")
                    plate.overrides["spiral_mode"] = vase == "1" || vase == "true" ? "1" : "0";
                if (!multi)
                    continue;
                auto order = [](const std::string& text) {
                    std::istringstream    input(text);
                    std::vector<unsigned> entries;
                    unsigned              value;
                    while (input >> value) {
                        if (entries.size() >= 1000)
                            throw std::runtime_error("Too many custom filament order ranges.");
                        entries.push_back(value);
                    }
                    if (!input.eof())
                        throw std::runtime_error("Invalid filament order.");
                    return entries;
                };
                plate.first_order = order(values["first_layer_print_sequence"]);
                auto later        = order(values["other_layers_print_sequence"]);
                if (!later.empty()) {
                    auto count = std::stoul(values["other_layers_print_sequence_nums"]);
                    if (!count || count > 100 || later.size() % count || later.size() / count < 3 || later.size() / count > 10)
                        throw std::runtime_error("Invalid custom filament order ranges.");
                    size_t stride = later.size() / count;
                    for (size_t i = 0; i < later.size(); i += stride)
                        plate.layer_orders.push_back(
                            {later[i], later[i + 1], std::vector<unsigned>(later.begin() + i + 2, later.begin() + i + stride)});
                }
            }
            if (native || !mapping.empty())
                result.plates = std::move(plates);
        }
        Vec bed = Vec::Zero();
        if (native) {
            const auto& plates = extras->at("plates");
            if (!plates.is_array())
                throw std::runtime_error(_("Cannot read the Slicer Klein project data."));
            if (!files.count(config_path) || !files.count(settings_path) || plates.size() != result.plates.size() ||
                mapping.size() != build.size() || settings.size() != build.size())
                return std::nullopt;
            result.active   = extras->at("active");
            result.commands = extras->at("commands").get<Properties>();
            size_t count    = 0;
            for (size_t i = 0; i < plates.size(); ++i) {
                const auto& info  = plates.at(i);
                auto&       plate = result.plates[i];
                plate.name        = info.at("name");
                plate.purge       = info.at("purge").get<decltype(plate.purge)>();
                plate.custom      = info.at("custom").get<decltype(plate.custom)>();
                for (auto& [key, value] : info.at("overrides").get<Properties>())
                    if (key != "print_sequence" && key != "spiral_mode")
                        plate.overrides[key] = value;
                if (!info.at("parts").is_array())
                    throw std::runtime_error(_("Cannot read the Slicer Klein project data."));
                for (auto& item : info.at("parts")) {
                    auto id    = std::to_string(item.at("id").get<int>());
                    auto where = mapping.find({id, 0});
                    if (count >= build.size() || build[count].id != id || !settings.count(id) || where == mapping.end() ||
                        where->second != i)
                        return std::nullopt;
                    ++count;
                }
            }
            if (count != build.size())
                return std::nullopt;
            if (result.active >= plates.size())
                throw std::runtime_error(_("Cannot read the Slicer Klein project data."));
            bed = Profiles::restore_settings(result, files.at(settings_path));
        }
        std::map<std::string, unsigned> instances;
        std::map<std::string, unsigned> indices;
        for (auto ref : build) {
            unsigned index = indices.emplace(ref.id, indices.size() + 1).first->second;
            auto&    obj   = objects.at({ref.file, ref.id});
            auto&    specs = volumes[ref.id];
            auto     where = mapping.find({ref.id, instances[ref.id]++});
            if (!mapping.empty() && where == mapping.end())
                throw std::runtime_error("Missing plate assignment for a 3MF instance.");
            auto  plate  = where == mapping.end() ? 0 : where->second;
            auto& target = result.plates[plate];
            auto  mesh   = std::make_shared<Mesh>();
            Part  part{obj.name.empty() ? display_name(path.stem()) : obj.name, mesh};
            part.printable = ref.printable;
            if (native) {
                // A saved model is one flat list of volumes. Count the model once, as on save.
                if (!budget-- || obj.components.size() > 4096)
                    throw std::runtime_error("Project exceeds the 3MF geometry limit.");
                if (!obj.mesh.empty() || obj.components.size() != std::max<size_t>(1, specs.size()))
                    return std::nullopt;
                for (auto& child : obj.components) {
                    auto& sub = objects.at({child.file, child.id});
                    if (!child.transform.matrix().isIdentity() || !sub.components.empty() || (!specs.empty() && !specs.count(child.id)))
                        return std::nullopt;
                    append_mesh(sub, child.transform, *mesh, part.facets);
                }
            } else
                resolve(objects, ref, *mesh, part.facets, budget);
            total += mesh->size();
            if (mesh->empty() || total > 15000000)
                throw std::runtime_error("Empty or oversized 3MF geometry.");
            if (native) {
                const auto& item = extras->at("plates").at(plate).at("parts").at(target.parts.size());
                part.scale       = item.at("scale");
                for (int i = 0; i < 3; ++i) {
                    part.rotation[i] = item.at("rotation").at(i);
                    part.position[i] = item.at("position").at(i);
                }
                auto expected = part.transform();
                expected.translation() += plate_offset(bed, plate, result.plates.size());
                if ((expected.matrix() - ref.transform.matrix()).cwiseAbs().maxCoeff() > 0.0001f)
                    return std::nullopt;
                part.check_transform();
            }
            auto& data = settings[ref.id];
            if (native || !data["name"].empty())
                part.name = data["name"];
            part.overrides = read_settings(data);
            part.slot      = slot(data["extruder"], 1);
            part.ranges    = ranges[index];
            if (curves.count(index)) {
                double height = curve_height(part, native);
                if (height <= 0 || curves[index].back().first > height + .01)
                    throw std::runtime_error("Height profile exceeds the model.");
                for (auto& [z, h] : curves[index])
                    part.curve.emplace_back(std::min(1.L, z / height), h);
                if (part.curve.front().first > 0)
                    part.curve.insert(part.curve.begin(), {0, part.curve.front().second});
                if (part.curve.back().first < 1)
                    part.curve.push_back({1, part.curve.back().second});
            }
            std::set<std::string> matched;
            if (!obj.components.empty() && (!native || !specs.empty())) {
                for (auto& child : obj.components) {
                    auto& sub = objects.at({child.file, child.id});
                    if (!sub.components.empty()) {
                        if (!specs.empty())
                            throw std::runtime_error("Cannot map modifiers in nested 3MF assemblies.");
                        part.volumes.clear();
                        break;
                    }
                    Volume v{child.id, sub.mesh.size() / 3};
                    if (specs.count(child.id)) {
                        v           = specs.at(child.id);
                        v.triangles = sub.mesh.size() / 3;
                        matched.insert(child.id);
                    }
                    if (!native && v.name.empty())
                        v.name = part.name;
                    part.volumes.push_back(std::move(v));
                }
            } else if (specs.size() == 1) {
                auto v      = specs.begin()->second;
                v.triangles = part.mesh->size() / 3;
                part.volumes.push_back(v);
                matched.insert(specs.begin()->first);
            }
            if (matched.size() != specs.size())
                throw std::runtime_error("Cannot match all 3MF parts to their geometry.");
            if (!native && part.volumes.size() == 1 && part.volumes[0].role == Role::Solid) {
                auto& v = part.volumes[0];
                if (v.slot)
                    part.slot = v.slot;
                for (auto& [key, value] : v.overrides)
                    part.overrides[key] = value;
                part.volumes.clear();
            }
            part.check_volumes();
            if (!multi)
                for (auto& [idx, s] : part.facets)
                    s[0] = 0;
            if (!native) {
                Bounds box;
                for (auto& v : *part.mesh)
                    box.extend(v);
                Vec pos = box.center();
                if (profiles && !result.machine.empty() && plate)
                    pos -= plate_offset(profiles->machine(result).bed, plate, result.plates.size());
                part.place(pos.x(), pos.y());
            }
            target.parts.push_back(std::move(part));
            target.selected = 0;
        }
        if (native && files.count(actions_path))
            read_actions(result, files.at(actions_path));
        return Document{std::move(result), format};
    };
    try {
        if (files.count(project_path)) {
            auto extras = Json::parse(files.at(project_path));
            if (extras.at("version") != 1)
                throw std::runtime_error(_("Unsupported project version."));
            if (auto document = read(&extras))
                return std::move(*document);
        }
    } catch (const Json::exception&) {
        throw std::runtime_error(_("Cannot read the Slicer Klein project data."));
    } catch (const std::logic_error&) {
        throw std::runtime_error(_("Cannot read the Slicer Klein project data."));
    }
    // Foreign projects and builds changed by another editor use the same import rules.
    return read(nullptr).value();
}

void save_project(const fs::path& path, const Project& project, ProjectFormat format, const Profiles* profiles)
{
    const bool  native  = format == ProjectFormat::Native;
    const bool  generic = format == ProjectFormat::Geometry;
    Vec         bed     = Vec::Zero();
    std::string pause   = "M601";
    if (!generic && profiles && profiles->machines().count(project.machine)) {
        bed = profiles->machine(project).bed;
        if (native)
            pause = xml_text(profiles->value(profiles->defaults(project.machine), "machine_pause_gcode"));
    }
    Json               metadata = {{"version", 1}, {"commands", project.commands}, {"active", project.active}, {"plates", Json::array()}};
    std::ostringstream model, build, config, ranges, plates, curves, actions;
    curves.imbue(std::locale::classic());
    curves << std::setprecision(native ? std::numeric_limits<long double>::max_digits10 : 9);
    actions.imbue(std::locale::classic());
    actions << std::setprecision(17);
    config << "<config>";
    ranges << "<objects>";
    size_t plate_id = 0;
    for (auto* s : {&model, &build}) {
        s->imbue(std::locale::classic());
        *s << std::setprecision(9);
    }
    model << R"(<model unit="millimeter" xmlns="http://schemas.microsoft.com/3dmanufacturing/core/2015/02")"
          << (!generic ?
                  R"( xmlns:BambuStudio="http://schemas.bambulab.com/package/2021"><metadata name="Application">BambuStudio-2.0.0.7</metadata><metadata name="BambuStudio:3mfVersion">1</metadata>)" :
                  ">")
          << "<resources>";
    // 3MF Core has a single build. Separate plates in XY for other readers.
    float  right = 0;
    int    id = 0, resource_id = 0;
    size_t vertices = 0;
    if (project.plates.size() > 256)
        throw std::runtime_error("Too many plates.");
    for (auto& plate : project.plates) {
        Vec offset = Vec::Zero();
        if (generic) {
            Bounds used;
            for (auto& part : plate.parts)
                used.extend(part.bounds());
            if (!used.isEmpty()) {
                offset.x() = right > 0 ? right - used.min().x() : 0;
                right      = used.max().x() + offset.x() + 20;
            }
        }
        Json info;
        if (native) {
            auto overrides = plate.overrides;
            overrides.erase("print_sequence");
            overrides.erase("spiral_mode");
            info = {{"name", plate.name},
                    {"overrides", overrides},
                    {"purge", plate.purge},
                    {"custom", plate.custom},
                    {"parts", Json::array()}};
            write_actions(actions, project, plate_id, pause);
        }
        if (!generic) {
            offset = plate_offset(bed, plate_id, project.plates.size());
            plates << R"(<plate><metadata key="plater_id" value=")" << plate_id + 1 << R"("/><metadata key="plater_name" value=""/>)";
            // The vendor command line crashes on a nonempty plater_name.
            auto attribute = [&](const std::string& key, const std::string& value) {
                plates << R"(<metadata key=")" << key << R"(" value=")" << xml_text(value) << R"("/>)";
            };
            attribute("locked", plate.locked ? "true" : "false");
            attribute("bed_type", plate.bed_type);
            if (plate.overrides.count("print_sequence"))
                attribute("print_sequence", plate.overrides.at("print_sequence"));
            if (plate.overrides.count("spiral_mode")) {
                auto& value = plate.overrides.at("spiral_mode");
                attribute("spiral_mode", native ? (value == "1" ? "true" : "false") : value);
            }
            auto order = [&](auto ids, const char* key) {
                plates << R"(<metadata key=")" << key << R"(" value=")";
                for (size_t i = 0; i < ids.size(); ++i)
                    plates << (i ? " " : "") << ids[i];
                plates << R"("/>)";
            };
            if (!plate.first_order.empty())
                order(plate.first_order, "first_layer_print_sequence");
            if (!plate.layer_orders.empty()) {
                std::vector<unsigned> ids;
                for (auto& range : plate.layer_orders) {
                    ids.insert(ids.end(), {range.from, range.to});
                    ids.insert(ids.end(), range.slots.begin(), range.slots.end());
                }
                order(ids, "other_layers_print_sequence");
                attribute("other_layers_print_sequence_nums", std::to_string(plate.layer_orders.size()));
            }
        }
        ++plate_id;
        std::vector<Part> stacks;
        if (format == ProjectFormat::Presets &&
            std::any_of(plate.parts.begin(), plate.parts.end(), [](const Part& p) { return p.printable && p.position.z() > 0; }))
            stacks = print_stacks(plate);
        for (auto& part : stacks.empty() ? plate.parts : stacks) {
            vertices += part.mesh->size();
            if (++id > 10000 || vertices > 15000000)
                throw std::runtime_error("Project exceeds the 3MF geometry limit.");
            part.check_volumes();
            if (generic && part.has_modifiers())
                throw std::runtime_error(
                    "Generic geometry cannot represent negative parts or modifiers. Export an Anycubic project instead.");
            auto serialized = [](auto& key, auto& value) { return xml_text(value + (key == "sparse_infill_density" ? "%" : "")); };
            auto spans      = !generic ? part.volumes : std::vector<Volume>{};
            if (spans.empty())
                spans.push_back({part.name, part.mesh->size() / 3});
            int build_id = !generic ? resource_id + int(spans.size()) + 1 : id;
            if (native)
                info["parts"].push_back({{"id", build_id},
                                         {"scale", part.scale},
                                         {"rotation", {part.rotation.x(), part.rotation.y(), part.rotation.z()}},
                                         {"position", {part.position.x(), part.position.y(), part.position.z()}}});
            if (!generic) {
                config << R"(<object id=")" << build_id << R"("><metadata key="name" value=")" << xml_text(part.name)
                       << R"("/><metadata key="extruder" value=")" << part.slot << R"("/>)";
                for (auto& [key, v] : part.overrides)
                    config << R"(<metadata key=")" << xml_text(key) << R"(" value=")" << serialized(key, v) << R"("/>)";
            }
            size_t             begin = 0;
            std::ostringstream components;
            for (auto& span : spans) {
                int mesh_id = !generic ? ++resource_id : id;
                model << "<object id=\"" << mesh_id << "\" type=\"model\"><mesh><vertices>";
                std::map<std::array<float, 3>, size_t> ids;
                std::vector<size_t>                    indexes;
                for (size_t n = begin; n < begin + 3 * span.triangles; ++n) {
                    auto& v            = part.mesh->at(n);
                    auto [it, created] = ids.emplace(std::array<float, 3>{v.x(), v.y(), v.z()}, ids.size());
                    indexes.push_back(it->second);
                    if (created)
                        model << "<vertex x=\"" << v.x() << "\" y=\"" << v.y() << "\" z=\"" << v.z() << "\"/>";
                }
                model << "</vertices><triangles>";
                for (size_t i = 0; i < indexes.size(); i += 3) {
                    model << R"(<triangle v1=")" << indexes[i] << R"(" v2=")" << indexes[i + 1] << R"(" v3=")" << indexes[i + 2] << "\"";
                    auto it = part.facets.find((begin + i) / 3);
                    if (!generic && it != part.facets.end())
                        for (int j = 0; j < 4; j++)
                            if (it->second[j])
                                model << " " << annotations[j] << "=\"" << paint_code(it->second[j]) << "\"";
                    model << "/>";
                }
                model << "</triangles></mesh></object>";
                begin += 3 * span.triangles;
                if (!generic) {
                    components << R"(<component objectid=")" << mesh_id << R"("/>)";
                    // An implicit solid has no volume metadata. Even a single explicit part keeps its own name and settings.
                    if (native && part.volumes.empty())
                        continue;
                    config << R"(<part id=")" << mesh_id << R"(" subtype=")" << roles[int(span.role)] << R"("><metadata key="name" value=")"
                           << xml_text(span.name) << R"("/>)";
                    if (span.slot)
                        config << R"(<metadata key="extruder" value=")" << span.slot << R"("/>)";
                    for (auto& [key, v] : span.overrides)
                        config << R"(<metadata key=")" << xml_text(key) << R"(" value=")" << serialized(key, v) << R"("/>)";
                    config << "</part>";
                }
            }
            if (!generic) {
                ++resource_id;
                model << R"(<object id=")" << build_id << R"(" type="model"><components>)" << components.str() << "</components></object>";
                config << "</object>";
                plates << R"(<model_instance><metadata key="object_id" value=")" << build_id
                       << R"("/><metadata key="instance_id" value="0"/><metadata key="identify_id" value=")" << id
                       << R"("/></model_instance>)";
                if (!part.curve.empty()) {
                    curves << "object_id=" << id << "|";
                    auto height = curve_height(part, native);
                    for (size_t j = 0; j < part.curve.size(); ++j) {
                        auto [z, h] = part.curve[j];
                        // Convert normalized Z to millimetres without rounding away an input bit.
                        auto mm = native ? static_cast<long double>(z) * height : z * height;
                        curves << (j ? ";" : "") << mm << ";" << h;
                    }
                    curves << "\n";
                }
                if (!part.ranges.empty()) {
                    ranges << R"(<object id=")" << id << R"(">)";
                    for (auto& r : part.ranges) {
                        auto height = [&](float z) { return native ? Json(z).dump() : decimal(z); };
                        ranges << R"(<range min_z=")" << height(r.low) << R"(" max_z=")" << height(r.high) << R"(">)";
                        for (auto& [k, v] : r.settings)
                            ranges << R"(<option opt_key=")" << xml_text(k) << R"(">)" << serialized(k, v) << "</option>";
                        ranges << "</range>";
                    }
                    ranges << "</object>";
                }
            }
            auto t = part.transform();
            t.translation() += offset;
            build << "<item printable=\"" << (part.printable ? 1 : 0) << "\" objectid=\"" << build_id << "\" transform=\"";
            for (int c = 0; c < 4; ++c)
                for (int r = 0; r < 3; ++r)
                    build << ((c || r) ? " " : "") << t.matrix()(r, c);
            build << "\"/>";
        }
        plates << "</plate>";
        if (native)
            metadata["plates"].push_back(std::move(info));
    }
    model << "</resources><build>" << build.str() << "</build></model>";
    auto   extras   = native ? metadata.dump() : std::string{};
    auto   settings = generic ? std::string{} : Profiles::vendor_settings(project, format, profiles);
    auto   layers   = actions.tellp() > 0 ? "<custom_gcodes_per_layer>" + actions.str() + "</custom_gcodes_per_layer>" : std::string{};
    auto   model_settings = generic ? std::string{} : config.str() + plates.str() + "</config>";
    auto   height_ranges  = ranges.tellp() > 9 ? ranges.str() + "</objects>" : std::string{};
    size_t total          = size_t(model.tellp()) + size_t(curves.tellp()) + model_settings.size() + height_ranges.size() + extras.size() +
                   settings.size() + layers.size();
    if (extras.size() > metadata_limit || settings.size() > metadata_limit || layers.size() > metadata_limit ||
        model.tellp() > 250 * 1024 * 1024 || total > archive_limit)
        throw std::runtime_error("This project exceeds the 3MF size limit.");
    AtomicFile                                              file(path);
    std::unique_ptr<archive, decltype(&archive_write_free)> a(archive_write_new(), archive_write_free);
    archive_write_set_format_zip(a.get());
    if (archive_write_open_fd(a.get(), file.descriptor()) != ARCHIVE_OK)
        throw std::runtime_error("Cannot open project for writing.");
    add(a.get(), "[Content_Types].xml", R"(<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">
<Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>
<Default Extension="model" ContentType="application/vnd.ms-package.3dmanufacturing-3dmodel+xml"/>
<Default Extension="json" ContentType="application/json"/></Types>)");
    add(a.get(), "_rels/.rels", R"(<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">
<Relationship Target="/3D/3dmodel.model" Id="rel0" Type="http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel"/></Relationships>)");
    add(a.get(), model_path, model.str());
    if (!generic) {
        add(a.get(), settings_path, settings);
        add(a.get(), config_path, model_settings);
        if (curves.tellp() > 0)
            add(a.get(), curve_path, curves.str());
        if (!height_ranges.empty())
            add(a.get(), ranges_path, height_ranges);
    }
    if (!layers.empty())
        add(a.get(), actions_path, layers);
    if (native)
        add(a.get(), project_path, extras);
    if (archive_write_close(a.get()) != ARCHIVE_OK)
        throw std::runtime_error("Project save failed.");
    file.commit();
}
} // namespace SlicerKlein::App
