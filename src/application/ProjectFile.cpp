#include "Workspace.hpp"
#include "Geometry.hpp"
#include "Profiles.hpp"
#include <archive.h>
#include <archive_entry.h>
#include <libxml/parser.h>
#include <nlohmann/json.hpp>
#include <fstream>
#include <iomanip>
#include <set>
#include <sstream>
#include <stdexcept>
#include <unistd.h>

namespace SlicerKlein::App {
namespace {
using Json                          = nlohmann::json;
using Files                         = std::map<std::string, std::string>;
constexpr char        model_path[]  = "3D/3dmodel.model";
constexpr char        curve_path[]  = "Metadata/layer_heights_profile.txt";
constexpr char        config_path[] = "Metadata/model_settings.config";
constexpr char        ranges_path[] = "Metadata/layer_config_ranges.xml";
constexpr const char* roles[]       = {"normal_part", "negative_part", "modifier_part", "support_enforcer", "support_blocker"};
Role                  read_role(const std::string& value)
{
    if (value.empty())
        return Role::Solid;
    for (unsigned i = 0; i < std::size(roles); ++i)
        if (roles[i] == value)
            return Role(i);
    throw std::runtime_error("Unsupported 3MF part type: " + value);
}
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
    return text;
}
constexpr char settings_path[] = "Metadata/project_settings.config";
constexpr char project_path[]  = "Metadata/gnome-slicer.json";

Files read_archive(const fs::path& path)
{
    std::unique_ptr<archive, decltype(&archive_read_free)> reader(archive_read_new(), archive_read_free);
    auto                                                   a = reader.get();
    archive_read_support_format_zip(a);
    if (archive_read_open_filename(a, path.c_str(), 65536) != ARCHIVE_OK)
        throw std::runtime_error("Cannot open this 3MF archive.");
    Files          files;
    size_t         remaining = 256 * 1024 * 1024;
    archive_entry* entry;
    int            status;
    while ((status = archive_read_next_header(a, &entry)) == ARCHIVE_OK) {
        const char* entry_path = archive_entry_pathname(entry);
        if (!entry_path)
            throw std::runtime_error("Missing 3MF archive entry path.");
        std::string name = entry_path;
        if (name != curve_path && name != config_path && name != ranges_path && name != project_path && name != settings_path &&
            fs::path(name).extension() != ".model")
            continue;
        auto size = archive_entry_size(entry);
        if (files.count(name) || ((name == project_path || name == settings_path) && size > 4 * 1024 * 1024) || size < 0 ||
            size_t(size) > remaining || files.size() >= 256)
            throw std::runtime_error("3MF project is too large.");
        remaining -= size;
        auto& data = files[name];
        data.resize(size);
        if (archive_read_data(a, data.data(), size) != size)
            throw std::runtime_error("Incomplete 3MF archive.");
    }
    if (status != ARCHIVE_EOF || !files.count(model_path))
        throw std::runtime_error("Missing or unreadable 3MF model.");
    return files;
}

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

void parse(const std::string& data, const std::string& file, Objects& objects, std::vector<Reference>& build)
{
    std::unique_ptr<xmlDoc, decltype(&xmlFreeDoc)> doc(xmlReadMemory(data.data(), data.size(), nullptr, nullptr,
                                                                     XML_PARSE_NONET | XML_PARSE_NOBLANKS | XML_PARSE_NOERROR |
                                                                         XML_PARSE_NOWARNING),
                                                       xmlFreeDoc);
    if (!doc || doc->intSubset || doc->extSubset)
        throw std::runtime_error("Unsupported 3MF XML.");
    auto root = xmlDocGetRootElement(doc.get());
    if (!root || attr(root, "unit", "millimeter") != "millimeter")
        throw std::runtime_error("Only millimetre 3MF projects are supported.");
    for (auto group = root->children; group; group = group->next)
        for (auto node = group->children; node; node = node->next) {
            if (is(group, "build") && file == model_path && is(node, "item"))
                build.push_back(reference(node, file));
            if (!is(group, "resources") || !is(node, "object"))
                continue;
            auto& obj = objects[{file, attr(node, "id")}];
            obj.name  = attr(node, "name");
            Mesh vertices;
            for (auto part = node->children; part; part = part->next) {
                if (is(part, "components"))
                    for (auto n = part->children; n; n = n->next)
                        if (is(n, "component"))
                            obj.components.push_back(reference(n, file));
                if (!is(part, "mesh"))
                    continue;
                for (auto section = part->children; section; section = section->next)
                    for (auto n = section->children; n; n = n->next) {
                        if (is(n, "vertex"))
                            vertices.emplace_back(std::stof(attr(n, "x")), std::stof(attr(n, "y")), std::stof(attr(n, "z")));
                        if (is(n, "triangle")) {
                            Paint paint{};
                            for (unsigned i = 0; i < 4; i++) {
                                auto code = attr(n, annotations[i]);
                                if (!code.empty())
                                    for (unsigned j = 1; j <= (i ? 2u : 8u); ++j)
                                        if (paint_code(j) == code)
                                            paint[i] = j;
                            }
                            if (paint != Paint{})
                                obj.facets[obj.mesh.size() / 3] = paint;
                            for (auto key : {"v1", "v2", "v3"})
                                obj.mesh.push_back(vertices.at(std::stoul(attr(n, key))));
                        }
                    }
            }
        }
}

void resolve(const Objects& objects, const Reference& ref, Mesh& mesh, std::map<unsigned, Paint>& paint, size_t& budget, int depth = 0)
{
    if (depth > 32 || !budget--)
        throw std::runtime_error("Excessive nesting in 3MF file.");
    const auto& obj = objects.at({ref.file, ref.id});
    for (auto& [face, s] : obj.facets)
        paint[mesh.size() / 3 + face] = s;
    for (auto& v : obj.mesh) {
        Vec point = ref.transform * v;
        if (!point.allFinite() || point.cwiseAbs().maxCoeff() > 1e7 || mesh.size() >= 15000000)
            throw std::runtime_error("Invalid or oversized 3MF mesh.");
        mesh.push_back(point);
    }
    for (auto child : obj.components) {
        child.transform = ref.transform * child.transform;
        resolve(objects, child, mesh, paint, budget, depth + 1);
    }
}
} // namespace

Document open_project(const fs::path& path, const Project& defaults, const Profiles* profiles)
{
    auto                   files = read_archive(path);
    Objects                objects;
    std::vector<Reference> build;
    for (auto& [name, data] : files)
        if (fs::path(name).extension() == ".model")
            parse(data, name, objects, build);
    Project result = defaults;
    result.active  = 0;
    result.plates  = {{path.stem().string(), {}, -1}};
    size_t budget = 10000, total = 0;
    auto   read_part = [&](Reference ref) {
        auto                      mesh = std::make_shared<Mesh>();
        std::map<unsigned, Paint> paint;
        resolve(objects, ref, *mesh, paint, budget);
        total += mesh->size();
        if (mesh->empty() || total > 15000000)
            throw std::runtime_error("Empty or oversized 3MF geometry.");
        auto name = objects.at({ref.file, ref.id}).name;
        Part part{name.empty() ? path.stem().string() : name, mesh};
        part.facets    = std::move(paint);
        part.printable = ref.printable;
        return part;
    };
    auto format              = ProjectFormat::Geometry;
    result.commands_approved = false;
    if (files.count(project_path)) {
        format        = ProjectFormat::Native;
        auto metadata = Json::parse(files.at(project_path));
        if (metadata.at("version") != 1 && metadata.at("version") != 2 && metadata.at("version") != 3)
            throw std::runtime_error("Unsupported project version.");
        result.machine           = metadata.at("machine");
        result.process           = metadata.at("process");
        result.filament          = metadata.at("filament");
        result.overrides         = metadata.at("overrides").get<Properties>();
        result.commands          = metadata.value("commands", Properties{});
        result.commands_approved = false;
        result.colors            = metadata.value("colors", decltype(result.colors){});
        result.materials         = metadata.value("materials", decltype(result.materials){});
        result.plates.clear();
        for (auto& plate : metadata.at("plates")) {
            if (result.plates.size() >= 256)
                throw std::runtime_error("Too many plates.");
            Plate next{plate.at("name"), {}, -1};
            next.locked      = plate.value("locked", false);
            next.bed_type    = plate.value("surface", next.bed_type);
            next.overrides   = plate.value("overrides", Properties{});
            next.purge       = plate.value("purge", decltype(next.purge){});
            next.tower_x     = plate.value("tower_x", 15.f);
            next.tower_y     = plate.value("tower_y", 220.f);
            next.first_order = plate.value("first", std::vector<unsigned>{});
            if (plate.contains("orders")) {
                for (auto& range : plate.at("orders"))
                    next.layer_orders.push_back({range.at(0), range.at(1), range.at(2).get<std::vector<unsigned>>()});
            } else if (auto legacy = plate.value("later", std::vector<unsigned>{}); !legacy.empty()) {
                next.layer_orders.push_back({plate.value("from", 2u), plate.value("to", 100000u), legacy});
            }
            for (auto& command : plate.value("custom", Json::array()))
                next.custom[command.at(0).get<double>()] = command.at(1).get<std::string>();
            for (auto& change : plate.value("changes", Json::array()))
                next.changes[change.at(0).get<double>()] = change.at(1).get<unsigned>();
            for (auto& item : plate.at("parts")) {
                Part part      = read_part({model_path, std::to_string(item.at("id").get<int>())});
                part.name      = item.at("name");
                part.scale     = item.at("scale");
                part.slot      = item.value("slot", 1u);
                part.curve     = item.value("curve", decltype(part.curve){});
                part.printable = item.value("printable", true);
                for (auto& volume : item.value("volumes", Json::array())) {
                    part.volumes.push_back({volume.at("name"), volume.at("triangles"), read_role(volume.at("role")), volume.at("slot"),
                                            volume.at("overrides").get<Properties>()});
                }
                part.check_volumes();
                part.overrides = item.value("overrides", Properties{});
                for (auto& r : item.value("ranges", Json::array()))
                    part.ranges.push_back({r.at(0).get<float>(), r.at(1).get<float>(), r.at(2).get<Properties>()});
                for (int i = 0; i < 3; i++) {
                    part.rotation[i] = item.at("rotation").at(i);
                    part.position[i] = item.at("position").at(i);
                }
                if (!part.position.allFinite() || !part.rotation.allFinite() || !std::isfinite(part.scale) || part.slot < 1 ||
                    part.slot > 8 || part.scale < 0.01f || part.scale > 100 || part.position.z() < 0 ||
                    part.rotation.cwiseAbs().maxCoeff() > 360 || part.position.cwiseAbs().maxCoeff() > 1000)
                    throw std::runtime_error("Invalid project transform.");
                next.parts.push_back(std::move(part));
                next.selected = 0;
            }
            result.plates.push_back(std::move(next));
        }
        result.active = metadata.at("active");
        if (result.active >= result.plates.size())
            throw std::runtime_error("Invalid project plate.");
    } else {
        if (build.empty())
            throw std::runtime_error("No printable models in this 3MF file.");
        if (profiles && files.count(settings_path) && profiles->import_settings(result, files.at(settings_path)))
            format = ProjectFormat::Presets;
        std::map<std::string, Properties>                          settings;
        std::map<std::string, std::map<std::string, Volume>>       volumes;
        std::map<unsigned, std::vector<HeightRange>>               ranges;
        std::map<unsigned, std::vector<std::pair<double, double>>> curves;
        auto options       = format == ProjectFormat::Presets ? profiles->fields(result) : std::vector<Field>{};
        auto read_settings = [&](const Properties& values) {
            Properties accepted;
            for (auto& field : options) {
                if (!Profiles::object_field(field.key) || !values.count(field.key))
                    continue;
                auto v = values.at(field.key);
                if (!v.empty() && v.back() == '%')
                    v.pop_back();
                if (field.accepts(v))
                    accepted[field.key] = v;
            }
            return accepted;
        };
        bool multi = format == ProjectFormat::Presets && profiles->supports_slots(result);
        auto slot  = [&](const std::string& id, unsigned fallback) {
            return multi && id.size() == 1 && id[0] >= '1' && id[0] <= '8' ? unsigned(id[0] - '0') : fallback;
        };
        if (!options.empty() && files.count(ranges_path)) {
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
                            if (!accepted.empty())
                                ranges[id].push_back({std::stof(attr(r, "min_z")), std::stof(attr(r, "max_z")), accepted});
                        }
                }
        }
        if (!options.empty() && files.count(curve_path)) {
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
                double z, h;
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
                            if (role == Role::Modifier && read_settings(data).empty())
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
                if (options.empty())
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
            if (!mapping.empty())
                result.plates = std::move(plates);
        }
        std::map<std::string, unsigned> instances;
        size_t                          columns = std::ceil(std::sqrt(result.plates.size()));
        std::map<std::string, unsigned> indices;
        for (auto ref : build) {
            unsigned index = indices.emplace(ref.id, indices.size() + 1).first->second;
            auto&    obj   = objects.at({ref.file, ref.id});
            auto&    specs = volumes[ref.id];
            auto     part  = read_part(ref);
            auto&    data  = settings[ref.id];
            if (!data["name"].empty())
                part.name = data["name"];
            part.overrides = read_settings(data);
            part.slot      = slot(data["extruder"], 1);
            part.ranges    = ranges[index];
            part.curve     = curves[index];
            if (!part.curve.empty()) {
                double height = part.bounds().sizes().z();
                if (height <= 0 || part.curve.back().first > height + .01)
                    throw std::runtime_error("Height profile exceeds the model.");
                for (auto& [z, h] : part.curve)
                    z = std::min(1., z / height);
                if (part.curve.front().first > 0)
                    part.curve.insert(part.curve.begin(), {0, part.curve.front().second});
                if (part.curve.back().first < 1)
                    part.curve.push_back({1, part.curve.back().second});
            }
            std::set<std::string> matched;
            if (!obj.components.empty()) {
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
                    if (v.name.empty())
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
            if (part.volumes.size() == 1 && part.volumes[0].role == Role::Solid) {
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
            auto where = mapping.find({ref.id, instances[ref.id]++});
            if (!mapping.empty() && where == mapping.end())
                throw std::runtime_error("Missing plate assignment for a 3MF instance.");
            auto   plate = where == mapping.end() ? 0 : where->second;
            Bounds box;
            for (auto& v : *part.mesh)
                box.extend(v);
            Vec pos = box.center();
            if (profiles && !result.machine.empty() && plate) {
                auto bed = profiles->machine(result).bed;
                pos.x() -= bed.x() * 1.2f * (plate % columns);
                pos.y() += bed.y() * 1.2f * (plate / columns);
            }
            part.place(pos.x(), pos.y());
            result.plates[plate].parts.push_back(std::move(part));
            result.plates[plate].selected = 0;
        }
    }
    return {std::move(result), format};
}

void save_project(const fs::path& path, const Project& project, bool generic, const Profiles* vendor)
{
    Json               metadata = {{"version", 3},
                                   {"commands", project.commands},
                                   {"colors", project.colors},
                                   {"materials", project.materials},
                                   {"machine", project.machine},
                                   {"filament", project.filament},
                                   {"process", project.process},
                                   {"overrides", project.overrides},
                                   {"active", project.active},
                                   {"plates", Json::array()}};
    std::ostringstream model, build, config, ranges, plates, curves;
    curves.imbue(std::locale::classic());
    curves << std::setprecision(9);
    config << "<config>";
    ranges << "<objects>";
    size_t   plate_id = 0;
    unsigned columns  = std::ceil(std::sqrt(project.plates.size()));
    for (auto* s : {&model, &build}) {
        s->imbue(std::locale::classic());
        *s << std::setprecision(9);
    }
    model << R"(<model unit="millimeter" xmlns="http://schemas.microsoft.com/3dmanufacturing/core/2015/02" xmlns:BambuStudio="http://schemas.bambulab.com/package/2021">)";
    if (vendor)
        model << R"(<metadata name="Application">BambuStudio-2.0.0.7</metadata><metadata name="BambuStudio:3mfVersion">1</metadata>)";
    model << "<resources>";
    // 3MF Core has a single build. Separate plates in XY for other readers.
    float  right = 0;
    int    id = 0, resource_id = 0;
    size_t vertices = 0;
    if (project.plates.size() > 256)
        throw std::runtime_error("Too many plates.");
    for (auto& plate : project.plates) {
        Bounds used;
        for (auto& part : plate.parts)
            used.extend(part.bounds());
        float shift = right > 0 && !used.isEmpty() ? right - used.min().x() : 0;
        if (!used.isEmpty())
            right = used.max().x() + shift + 20;
        Json info = {{"name", plate.name},      {"locked", plate.locked},   {"surface", plate.bed_type}, {"overrides", plate.overrides},
                     {"purge", plate.purge},    {"tower_x", plate.tower_x}, {"tower_y", plate.tower_y},  {"first", plate.first_order},
                     {"orders", Json::array()}, {"custom", Json::array()},  {"changes", Json::array()},  {"parts", Json::array()}};
        for (auto& range : plate.layer_orders)
            info["orders"].push_back({range.from, range.to, range.slots});
        for (auto& [z, text] : plate.custom)
            info["custom"].push_back({z, text});
        for (auto& [z, slot] : plate.changes)
            info["changes"].push_back({z, slot});
        float shift_y = 0;
        if (vendor) {
            auto bed = vendor->machine(project).bed;
            shift    = bed.x() * 1.2f * (plate_id % columns);
            shift_y  = -bed.y() * 1.2f * (plate_id / columns);
            plates << R"(<plate><metadata key="plater_id" value=")" << plate_id + 1 << R"("/><metadata key="plater_name" value=""/>)";
            // 2.0.0.7 crashes on nonempty plater_name in CLI imports. Keep names in native metadata.
            auto attribute = [&](const std::string& key, const std::string& value) {
                plates << R"(<metadata key=")" << key << R"(" value=")" << xml_text(value) << R"("/>)";
            };
            attribute("locked", plate.locked ? "true" : "false");
            attribute("bed_type", plate.bed_type);
            for (auto key : {"print_sequence", "spiral_mode"})
                if (plate.overrides.count(key))
                    attribute(key, plate.overrides.at(key));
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
        if (vendor && std::any_of(plate.parts.begin(), plate.parts.end(), [](const Part& p) { return p.printable && p.position.z() > 0; }))
            stacks = print_stacks(plate);
        for (auto& part : stacks.empty() ? plate.parts : stacks) {
            vertices += part.mesh->size();
            if (++id > 10000 || vertices > 15000000)
                throw std::runtime_error("Project exceeds the 3MF geometry limit.");
            info["parts"].push_back({{"id", id},
                                     {"name", part.name},
                                     {"scale", part.scale},
                                     {"curve", part.curve},
                                     {"slot", part.slot},
                                     {"printable", part.printable},
                                     {"overrides", part.overrides},
                                     {"ranges", Json::array()},
                                     {"rotation", {part.rotation.x(), part.rotation.y(), part.rotation.z()}},
                                     {"position", {part.position.x(), part.position.y(), part.position.z()}}});
            for (auto& r : part.ranges)
                info["parts"].back()["ranges"].push_back({r.low, r.high, r.settings});
            part.check_volumes();
            if (generic && part.has_modifiers())
                throw std::runtime_error(
                    "Generic geometry cannot represent negative parts or modifiers. Export an Anycubic project instead.");
            for (auto& v : part.volumes)
                info["parts"].back()["volumes"].push_back({{"name", v.name},
                                                           {"role", roles[int(v.role)]},
                                                           {"triangles", v.triangles},
                                                           {"slot", v.slot},
                                                           {"overrides", v.overrides}});
            auto serialized = [](auto& key, auto& value) { return xml_text(value + (key == "sparse_infill_density" ? "%" : "")); };
            auto spans      = vendor ? part.volumes : std::vector<Volume>{};
            if (spans.empty())
                spans.push_back({part.name, part.mesh->size() / 3});
            int build_id = vendor ? resource_id + int(spans.size()) + 1 : id;
            if (vendor) {
                config << R"(<object id=")" << build_id << R"("><metadata key="name" value=")" << xml_text(part.name)
                       << R"("/><metadata key="extruder" value=")" << part.slot << R"("/>)";
                for (auto& [key, v] : part.overrides)
                    config << R"(<metadata key=")" << xml_text(key) << R"(" value=")" << serialized(key, v) << R"("/>)";
            }
            size_t             begin = 0;
            std::ostringstream components;
            for (auto& span : spans) {
                int mesh_id = vendor ? ++resource_id : id;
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
                if (vendor) {
                    components << R"(<component objectid=")" << mesh_id << R"("/>)";
                    config << R"(<part id=")" << mesh_id << R"(" subtype=")" << roles[int(span.role)] << R"("><metadata key="name" value=")"
                           << xml_text(span.name) << R"("/>)";
                    if (span.slot)
                        config << R"(<metadata key="extruder" value=")" << span.slot << R"("/>)";
                    for (auto& [key, v] : span.overrides)
                        config << R"(<metadata key=")" << xml_text(key) << R"(" value=")" << serialized(key, v) << R"("/>)";
                    config << "</part>";
                }
            }
            if (vendor) {
                ++resource_id;
                model << R"(<object id=")" << build_id << R"(" type="model"><components>)" << components.str() << "</components></object>";
                config << "</object>";
                plates << R"(<model_instance><metadata key="object_id" value=")" << build_id
                       << R"("/><metadata key="instance_id" value="0"/><metadata key="identify_id" value=")" << id
                       << R"("/></model_instance>)";
                if (!part.curve.empty()) {
                    curves << "object_id=" << id << "|";
                    for (size_t j = 0; j < part.curve.size(); ++j) {
                        auto [z, h] = part.curve[j];
                        curves << (j ? ";" : "") << z * part.bounds().sizes().z() << ";" << h;
                    }
                    curves << "\n";
                }
                if (!part.ranges.empty()) {
                    ranges << R"(<object id=")" << id << R"(">)";
                    for (auto& r : part.ranges) {
                        ranges << R"(<range min_z=")" << decimal(r.low) << R"(" max_z=")" << decimal(r.high) << R"(">)";
                        for (auto& [k, v] : r.settings)
                            ranges << R"(<option opt_key=")" << xml_text(k) << R"(">)" << serialized(k, v) << "</option>";
                        ranges << "</range>";
                    }
                    ranges << "</object>";
                }
            }
            auto t = part.transform();
            t.translation().y() += shift_y;
            t.translation().x() += shift;
            build << "<item printable=\"" << (part.printable ? 1 : 0) << "\" objectid=\"" << build_id << "\" transform=\"";
            for (int c = 0; c < 4; ++c)
                for (int r = 0; r < 3; ++r)
                    build << ((c || r) ? " " : "") << t.matrix()(r, c);
            build << "\"/>";
        }
        plates << "</plate>";
        metadata["plates"].push_back(std::move(info));
    }
    model << "</resources><build>" << build.str() << "</build></model>";
    if (metadata.dump().size() > 4 * 1024 * 1024 || model.tellp() > 250 * 1024 * 1024)
        throw std::runtime_error("This project exceeds the 3MF size limit.");
    std::unique_ptr<archive, decltype(&archive_write_free)> a(archive_write_new(), archive_write_free);
    archive_write_set_format_zip(a.get());
    std::string temp = path.string() + ".XXXXXX";
    int         fd   = mkstemp(temp.data());
    if (fd < 0)
        throw std::runtime_error("Cannot create the project file here.");
    try {
        if (archive_write_open_fd(a.get(), fd) != ARCHIVE_OK)
            throw std::runtime_error("Cannot open project for writing.");
        add(a.get(), "[Content_Types].xml", R"(<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">
<Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>
<Default Extension="model" ContentType="application/vnd.ms-package.3dmanufacturing-3dmodel+xml"/>
<Default Extension="json" ContentType="application/json"/></Types>)");
        add(a.get(), "_rels/.rels", R"(<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">
<Relationship Target="/3D/3dmodel.model" Id="rel0" Type="http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel"/></Relationships>)");
        add(a.get(), model_path, model.str());
        if (vendor) {
            add(a.get(), settings_path, vendor->vendor_settings(project));
            add(a.get(), config_path, config.str() + plates.str() + "</config>");
            if (curves.tellp() > 0)
                add(a.get(), curve_path, curves.str());
            if (ranges.tellp() > 9)
                add(a.get(), ranges_path, ranges.str() + "</objects>");
        }
        if (!generic && !vendor)
            add(a.get(), project_path, metadata.dump());
        if (archive_write_close(a.get()) != ARCHIVE_OK || fsync(fd) != 0)
            throw std::runtime_error("Project save failed.");
        fs::rename(temp, path);
        close(fd);
    } catch (...) {
        close(fd);
        unlink(temp.c_str());
        throw;
    }
}
} // namespace SlicerKlein::App
