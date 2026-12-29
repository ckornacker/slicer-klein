// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "Automation.hpp"
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <fstream>
#include <glib.h>

namespace SlicerKlein::App::Automation {
Exchange::Exchange(const fs::path& directory)
{
#ifdef O_PATH
    directory_fd = open(directory.c_str(), O_DIRECTORY | O_CLOEXEC | O_PATH);
#else
    directory_fd = open(directory.c_str(), O_DIRECTORY | O_CLOEXEC | O_RDONLY);
#endif
    require(directory_fd >= 0, "Choose an accessible exchange directory.");
}
Exchange::~Exchange() { close(directory_fd); }

File::File(int root, const std::string& name, bool reading) : root(root)
{
    require(root >= 0, "File access disabled. Configure a dedicated exchange directory.");
    require(!name.empty() && name.front() != '.' && name.find('/') == name.npos && name.find('\0') == name.npos,
            "Use a single non-hidden filename in the exchange directory.");
    auto pattern = (fs::temp_directory_path() / ".klein-XXXXXX").string();
    require(mkdtemp(pattern.data()) != nullptr, "Cannot stage file.");
    directory = pattern;
    path      = directory / name;
    if (!reading)
        return;
    try {
        int fd = openat(root, name.c_str(), O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
        require(fd >= 0, "Cannot open file. Check its name and avoid symbolic links.");
        struct Close
        {
            int fd;
            ~Close() { close(fd); }
        } close_file{fd};
        struct stat st{};
        require(!fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_nlink == 1 && st.st_size <= max_input_mib * 1024 * 1024,
                "Expected a regular file up to " + std::to_string(max_input_mib) + " MiB without links.");
        std::ofstream output(path, std::ios::binary);
        char          bytes[65536];
        off_t         left = st.st_size;
        while (left) {
            auto n = read(fd, bytes, std::min<off_t>(left, sizeof bytes));
            if (n < 0 && errno == EINTR)
                continue;
            require(n > 0, "Input changed during read.");
            output.write(bytes, n);
            left -= n;
        }
        output.close();
        require(bool(output), "Cannot stage input.");
    } catch (...) {
        std::error_code ec;
        fs::remove_all(directory, ec);
        throw;
    }
}
File::~File()
{
    std::error_code ec;
    fs::remove_all(directory, ec);
}
bool File::exists() const
{
    struct stat status{};
    if (fstatat(root, path.filename().c_str(), &status, AT_SYMLINK_NOFOLLOW) != 0) {
        require(errno == ENOENT, "Cannot check the output file.");
        return false;
    }
    require(S_ISREG(status.st_mode), "Refusing to overwrite a link or special file.");
    return true;
}

void File::publish(bool overwrite)
{
    // Never re-resolve the granted path, even if the directory has moved.
    auto name       = path.filename();
    auto publish_at = [&](int source, const char* file) {
        if (overwrite) {
            exists();
            return renameat(source, file, root, name.c_str());
        }
        return linkat(source, file, root, name.c_str(), 0);
    };
    require(chmod(path.c_str(), 0600) == 0, "Cannot protect output.");
    if (publish_at(AT_FDCWD, path.c_str()) == 0)
        return;
    require(errno == EXDEV, "Choose a new filename in a writable directory.");

    // External volumes need a private copy on the destination filesystem
    // before the same atomic publication. Never expose a partial export.
    auto temporary = ".klein-" + session_id();
    int  fd        = openat(root, temporary.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600);
    require(fd >= 0, "Cannot stage output.");
    struct Cleanup
    {
        int         root, fd;
        const char* name;
        ~Cleanup()
        {
            if (fd >= 0)
                close(fd);
            if (name)
                unlinkat(root, name, 0);
        }
    } cleanup{root, fd, temporary.c_str()};
    std::ifstream input(path, std::ios::binary);
    char          bytes[65536];
    while (input) {
        input.read(bytes, sizeof bytes);
        for (auto left = input.gcount(); left > 0;) {
            auto n = write(fd, bytes + (input.gcount() - left), left);
            if (n < 0 && errno == EINTR)
                continue;
            require(n > 0, "Cannot write output.");
            left -= n;
        }
    }
    require(input.eof() && !input.bad() && fsync(fd) == 0, "Cannot finish output.");
    cleanup.fd = -1;
    require(close(fd) == 0 && publish_at(root, temporary.c_str()) == 0, "Cannot publish output.");
    if (overwrite)
        cleanup.name = nullptr;
}
size_t find_plate(const Project& p, const std::string& id)
{
    for (size_t i = 0; i < p.plates.size(); ++i)
        if (p.plates[i].id == id)
            return i;
    throw Error("Unknown plate. Inspect the project again.");
}
size_t find_part(const Plate& plate, const std::string& id)
{
    for (size_t i = 0; i < plate.parts.size(); ++i)
        if (plate.parts[i].id == id)
            return i;
    throw Error("Model not found on this plate: " + id + ". Use models[].id or resolve a draft alias via aliases.");
}

namespace {
Part shape(const Json& a)
{
    Dimensions d;
    d.type = Structure(index_of(shapes, a.at("kind")));
    if (d.type == Structure::Tag)
        d = KEY_TAG;
    d.width  = a.value("width_mm", d.width);
    d.length = a.value("length_mm", d.length);
    d.height = a.value("height_mm", d.height);
    d.wall   = a.value("wall_mm", d.wall);
    d.radius = a.value("radius_mm", d.radius);
    d.hole   = a.value("hole_mm", d.hole);
    return make_structure(d);
}
Part letters(const Json& a)
{
    return lettering(a.at("text"), a.value("height_mm", 8.f), a.value("depth_mm", 1.f),
                     LetterStyle(index_of(styles, a.value("style", "bold"))));
}
void patch(Properties& out, const Json& values)
{
    for (auto& it : values.items()) {
        if (it.value() == "")
            out.erase(it.key());
        else
            out[it.key()] = it.value().get<std::string>();
    }
}
BrushPoint hit(const Part& p, const Json& a)
{
    auto f = a.at("facet").get<int>();
    require(size_t(f) < p.mesh->size() / 3, "Facet outside mesh.");
    const auto& m = *p.mesh;
    Vec         u = m[f * 3], v = m[f * 3 + 1], w = m[f * 3 + 2];
    Vec         center = p.transform() * ((u + v + w) / 3);
    if (!a.contains("point_mm"))
        return {f, center};
    Vec point = vector3(a.at("point_mm"));
    Vec q     = p.transform().inverse() * point;
    Vec n     = (v - u).cross(w - u);
    require(!n.isZero() && std::abs(n.normalized().dot(q - u)) * p.scale < .01f, "Point is off the selected facet.");
    for (auto edge : {std::pair<Vec, Vec>(u, v), {v, w}, {w, u}})
        require(n.normalized().dot((edge.second - edge.first).normalized().cross(q - edge.first)) * p.scale >= -.01f,
                "Point is outside the facet.");
    return {f, point};
}
void bounds(const Project& p)
{
    require(!p.plates.empty() && p.plates.size() <= 256, "Keep 1–256 plates.");
    size_t total = 0, faces = 0;
    for (auto& pl : p.plates) {
        total += pl.parts.size();
        for (auto& part : pl.parts) {
            faces += part.mesh->size() / 3;
            part.check_transform();
            require(part.bounds().sizes().maxCoeff() <= 1e6, "Transform exceeds native project limits.");
        }
    }
    require(total <= 4096 && faces <= 10000000, "Edit exceeds the automation geometry budget.");
}
} // namespace
void Draft::apply(const Json& operations, const Profiles& profiles, int root, const std::atomic_bool& stop)
{
    auto& p       = project;
    auto  resolve = [&](std::string id) { return aliases.count(id) ? aliases.at(id) : id; };
    for (auto& a : operations) {
        require(!stop, "Cancelled");
        auto  op    = a.at("op").get<std::string>();
        auto& pl    = p.plate();
        auto& parts = pl.parts;
        auto  bed   = profiles.machine(p).bed;
        auto  bind  = [&](const std::string& id) {
            if (a.contains("as")) {
                auto name = a.at("as").get<std::string>();
                require(aliases.emplace(name, id).second, "Use a unique alias within each batch.");
            }
        };
        auto target = [&](const std::string& key) { return find_part(pl, resolve(a.at(key))); };
        auto run    = [&] {
            if (op == "select_plate") {
                p.active = find_plate(p, resolve(a.at("plate_id")));
                return;
            }
            if (op == "duplicate_plate" || op == "add_plate") {
                append_plate(p, a.value("name", "Plate " + std::to_string(p.plates.size() + 1)), op == "duplicate_plate");
                bind(p.plate().id);
                return;
            }
            if (op == "plate" && a.size() == 2 && a.contains("locked")) {
                pl.locked = a.at("locked");
                return;
            }
            require(!pl.locked, "Unlock this plate in a separate operation before editing.");
            if (op == "plate") {
                pl.name     = a.value("name", pl.name);
                pl.bed_type = a.value("bed_type", pl.bed_type);
                pl.locked   = a.value("locked", pl.locked);
                move_plate(p, a.value("index", p.active));
                return;
            }
            if (op == "remove_plate") {
                remove_plate(p);
                return;
            }
            if (op == "shape" || op == "text") {
                auto part     = op == "shape" ? shape(a) : letters(a);
                part.name     = a.value("name", part.name);
                part.slot     = a.value("slot", 1u);
                part.position = a.contains("position_mm") ? vector3(a.at("position_mm")) : Vec(bed.x() / 2, bed.y() / 2, 0);
                bind(part.id);
                parts.push_back(std::move(part));
                pl.choose(parts.size() - 1);
                return;
            }
            if (op == "import" || op == "replace") {
                File input(root, a.at("path"), true);
                auto models = a.contains("depth_mm") ? std::vector<Part>{svg_model(input.path, a.at("depth_mm"))} :
                                                          import_models(input.path);
                require(!models.empty(), "No models found.");
                if (op == "replace") {
                    auto& part = parts.at(target("target"));
                    require(models.size() == 1 && part.volumes.empty(), "Replace a single non-assembly model.");
                    if (!part.facets.empty())
                        warnings.push_back("Replacement clears painting.");
                    part.mesh = models.front().mesh;
                    part.source.clear();
                    part.facets.clear();
                    return;
                }
                size_t first = parts.size();
                bind(models.front().id);
                for (auto& model : models) {
                    model.source.clear();
                    parts.push_back(std::move(model));
                }
                pl.choose(first);
                pl.arrange(bed, 6, false, first);
                return;
            }
            if (op == "arrange") {
                auto gap    = a.value("gap_mm", 6.f);
                bool rotate = a.value("rotate", false);
                if (a.value("distribute", false))
                    p.distribute(bed, gap, rotate);
                else if (!parts.empty())
                    pl.arrange(bed, gap, rotate);
                return;
            }
            if (op == "setup" || op == "profile") {
                require(std::none_of(p.plates.begin(), p.plates.end(), [](auto& plate) { return plate.locked; }),
                           "Unlock all plates before adapting profile settings.");
                auto previous = p;
                if (op == "setup") {
                    File input(root, a.at("path"), true);
                    auto setup  = profiles.load_setup(input.path);
                    p.machine   = setup.machine;
                    p.process   = setup.process;
                    p.filament  = setup.filament;
                    p.overrides = setup.overrides;
                    p.colors    = setup.colors;
                    p.materials = setup.materials;
                } else {
                    if (a.contains("machine") && a.at("machine") != p.machine) {
                        auto setup = profiles.defaults(a.at("machine"));
                        p.machine  = setup.machine;
                        p.process  = setup.process;
                        p.filament = setup.filament;
                        p.materials.clear();
                        p.overrides.clear();
                        p.commands.clear();
                    }
                    p.process  = a.value("process", p.process);
                    p.filament = a.value("filament", p.filament);
                }
                for (auto& lost : profiles.adapt_settings(p, previous))
                    warnings.push_back("Profile change resets " + lost);
                return;
            }
            if (op == "settings") {
                auto scope = a.at("scope");
                require((scope == "object") == a.contains("target"), "Use target only for object settings.");
                auto& values = scope == "object" ? parts.at(target("target")).overrides : scope == "plate" ? pl.overrides : p.overrides;
                patch(values, a.at("values"));
                return;
            }
            if (op == "commands") {
                patch(p.commands, a.at("values"));
                p.commands_approved = false;
                return;
            }
            if (op == "layer_action") {
                std::optional<unsigned>    slot;
                std::optional<std::string> code;
                if (a.contains("slot"))
                    slot = a.at("slot").get<unsigned>();
                if (a.contains("code"))
                    code = a.at("code").get<std::string>();
                set_layer_action(p, a.at("z_mm"), slot, std::move(code));
                return;
            }
            if (op == "material") {
                unsigned slot = a.at("slot");
                if (a.contains("color"))
                    p.colors[slot] = a.at("color").get<std::string>();
                if (a.contains("filament")) {
                    if (a.at("filament") == "")
                        p.materials.erase(slot);
                    else
                        p.materials[slot] = a.at("filament").get<std::string>();
                }
                return;
            }
            if (op == "order") {
                if (a.contains("first"))
                    pl.first_order = a.at("first").get<std::vector<unsigned>>();
                if (a.contains("later")) {
                    pl.layer_orders.clear();
                    for (auto& r : a.at("later"))
                        pl.layer_orders.push_back({r.at("from"), r.at("to"), r.at("slots").get<std::vector<unsigned>>()});
                }
                return;
            }
            if (op == "purge") {
                if (a.contains("tower_mm")) {
                    pl.tower_x = a.at("tower_mm")[0];
                    pl.tower_y = a.at("tower_mm")[1];
                }
                if (a.contains("matrix")) {
                    pl.purge.clear();
                    for (auto& r : a.at("matrix"))
                        pl.purge[(r.at("from").get<unsigned>() - 1) * 8 + r.at("to").get<unsigned>() - 1] = r.at("mm3");
                }
                return;
            }
            if (op == "calibration") {
                auto                     key = a.at("key").get<std::string>();
                std::vector<std::string> values;
                for (int i = -1; i <= 1; i++)
                    values.push_back(decimal(a.at("middle").get<double>() + i * a.at("step").get<double>()));
                calibration_plates(p, profiles, key, key, values);
                return;
            }
            size_t i    = target("target");
            auto&  part = parts[i];
            pl.choose(i);
            if (op == "delete") {
                pl.remove_selected();
                return;
            }
            if (op == "duplicate") {
                auto& dest = a.contains("destination") ? p.plates.at(find_plate(p, resolve(a.at("destination")))) : pl;
                require(!dest.locked, "Destination is locked.");
                auto copy         = part;
                copy.position.z() = 0;
                size_t first      = dest.parts.size();
                auto   fill       = a.value("fill", false);
                auto   count      = fill ? 500 : a.value("count", 1);
                require((copy.mesh->size() / 3) * count <= 10000000 && copy.facets.size() * count <= 2000000, "Too many copies.");
                for (int n = 0; n < count; ++n) {
                    copy.id = session_id();
                    dest.parts.push_back(copy);
                    if (fill) {
                        dest.arrange(bed, 6, false, first);
                        if (!dest.issue(bed).empty()) {
                            dest.parts.pop_back();
                            break;
                        }
                    }
                }
                require(dest.parts.size() > first, "No room for copies.");
                dest.arrange(bed, 6, false, first);
                dest.choose(first);
                bind(dest.parts[first].id);
                return;
            }
            if (op == "reorder") {
                auto index = a.at("index").get<size_t>();
                require(index < parts.size(), "Unknown model index.");
                auto item = std::move(part);
                parts.erase(parts.begin() + i);
                parts.insert(parts.begin() + index, std::move(item));
                pl.choose(index);
                return;
            }
            if (op == "transform") {
                part.name      = a.value("name", part.name);
                part.slot      = a.value("slot", part.slot);
                part.scale     = a.value("scale", part.scale);
                part.printable = a.value("printable", part.printable);
                if (a.contains("position_mm"))
                    part.position = vector3(a.at("position_mm"));
                if (a.contains("rotation_deg"))
                    part.rotation = vector3(a.at("rotation_deg"));
                return;
            }
            if (op == "stack") {
                auto base = target("base");
                require(base != i, "Choose a different base.");
                auto& lower       = parts[base];
                part.position     = lower.position;
                part.position.z() = lower.bounds().max().z();
                if (a.contains("offset_mm"))
                    for (int k = 0; k < 2; k++)
                        part.position[k] += a.at("offset_mm")[k].get<float>();
                check_contact(lower, part);
                return;
            }
            if (op == "volume") {
                auto  index = a.at("index").get<size_t>();
                auto& v     = part.volumes.at(index);
                v.name      = a.value("name", v.name);
                v.slot      = a.value("slot", v.slot);
                if (a.contains("role"))
                    v.role = Role(index_of(roles, a.at("role")));
                if (a.contains("settings"))
                    patch(v.overrides, a.at("settings"));
                if (a.contains("delta_mm"))
                    translate_volume(part, index, vector3(a.at("delta_mm")));
                part.check_volumes();
                return;
            }
            if (op == "ranges") {
                part.ranges.clear();
                for (auto& r : a.at("ranges"))
                    part.ranges.push_back({r.at("low_mm"), r.at("high_mm"), r.at("settings").get<Properties>()});
                return;
            }
            if (op == "curve") {
                part.curve = a.at("points").get<decltype(part.curve)>();
                return;
            }
            if (op == "adaptive") {
                part.curve = adaptive_layers(part, a.at("fine_mm"), a.at("coarse_mm"), a.value("smoothing", 0u));
                return;
            }
            if (op == "paint") {
                paint_surface(part, {hit(part, a)}, index_of(brushes, a.value("mode", "triangle")), a.at("mark"), a.value("radius_mm", 5.f));
                return;
            }
            if (op == "resize") {
                auto factors = vector3(a.at("factors"));
                require((part.bounds().sizes().cwiseProduct(factors)).cwiseAbs().maxCoeff() <= 10000, "Resized model is too large.");
                part = resize_model(part, factors);
                return;
            }
            if (op == "orient") {
                part              = orient(part, a.value("facet", -1));
                part.position.z() = 0;
                return;
            }
            if (op == "refine") {
                part = refine_mesh(part, a.value("levels", 1u));
                return;
            }
            if (op == "clean") {
                part = clean_mesh(part);
                return;
            }
            if (op == "ear") {
                auto ear      = primitive(Shape::Cylinder, a.value("diameter_mm", 12.f),
                                             std::stof(profiles.value(p, "initial_layer_print_height")));
                ear.printable = part.printable;
                ear.place(a.at("xy_mm")[0], a.at("xy_mm")[1]);
                auto out                = assemble({part, ear});
                out.id                  = part.id;
                out.volumes.back().name = "Adhesion ear";
                part                    = std::move(out);
                return;
            }
            if (op == "separate" || op == "cut" || op == "split") {
                require(op == "separate" || part.volumes.empty(), "Separate assembly volumes first.");
                std::vector<Part> pieces;
                if (op == "cut") {
                    int axis = index_of({"x", "y", "z"}, a.value("axis", "z"));
                    if (a.contains("count")) {
                        require(!a.contains("pin_mm") && !a.contains("offset_mm") && !a.contains("keep"),
                                   "Choose sections or a single cut.");
                        pieces = equal_sections(part, axis, a.at("count"));
                    } else {
                        pieces    = cut(part, axis, a.value("offset_mm", part.bounds().sizes()[axis] / 2), a.value("pin_mm", 0.f));
                        auto keep = a.value("keep", "both");
                        if (keep != "both")
                            pieces.erase(pieces.begin() + (keep == "low" ? 1 : 0));
                    }
                } else
                    pieces = op == "split" ? split_shells(part) : separate(part);
                require(!pieces.empty() && pieces.size() <= 4096, "Invalid part count.");
                if (!part.facets.empty() && op != "separate")
                    warnings.push_back("Splitting clears painting.");
                pieces.front().id = part.id;
                parts.erase(parts.begin() + i);
                parts.insert(parts.begin() + i, pieces.begin(), pieces.end());
                pl.choose(i);
                pl.arrange(bed);
                return;
            }
            require(part.volumes.empty(), "Separate assemblies first.");
            if (a.contains("others")) {
                std::set<size_t>  selected{i};
                std::vector<Part> group{part};
                for (auto& id : a.at("others")) {
                    auto j = find_part(pl, resolve(id));
                    require(selected.insert(j).second && parts[j].volumes.empty(), "Use distinct, separate models.");
                    group.push_back(parts[j]);
                }
                if (op != "assemble" && std::any_of(group.begin(), group.end(), [](auto& item) { return !item.facets.empty(); }))
                    warnings.push_back("Combining clears painting.");
                auto out   = op == "assemble" ? assemble(group) :
                                op == "group"    ? merged_mesh(group) :
                                                   combine(group, Boolean(index_of({"union", "subtract", "intersect"}, op)));
                out.id     = part.id;
                auto first = *selected.begin();
                for (auto it = selected.rbegin(); it != selected.rend(); ++it)
                    parts.erase(parts.begin() + *it);
                parts.insert(parts.begin() + first, std::move(out));
                pl.choose(first);
                return;
            }
            if (!part.facets.empty())
                warnings.push_back("Topology edit clears painting.");
            auto id = part.id;
            if (op == "simplify")
                part = simplify(part, a.at("tolerance_mm"));
            else {
                require(!a.contains("point_mm") || a.contains("facet"), "Specify a facet for a picked point.");
                auto plane = a.contains("facet") ? picked_plane(part, hit(part, a)) :
                                                      face_plane(part, Side(index_of(sides, a.value("side", "top"))));
                auto kind  = op == "hole" ? Relief::Through : op == "pocket" || op == "engrave" ? Relief::Recess : Relief::Raise;
                require(op == "emboss" || op == "engrave" || op == "hole" || op == "pocket" || op == "join", "Unsupported operation.");
                auto tool = a.contains("text") ? letters(a) : shape(a);
                part      = apply_tool(part, std::move(tool),
                                          {kind, plane, a.value("offset_x_mm", 0.f), a.value("offset_y_mm", 0.f), a.value("angle_deg", 0.f),
                                        a.value("fit", false)});
            }
            part.id = id;
        };
        try {
            run();
            bounds(p);
        } catch (const std::exception& e) {
            throw Error(op + ": " + e.what());
        }
    }
    if (prepare_edit(profiles, p))
        warnings.push_back("Filament order reset for changed slot count.");
}
} // namespace SlicerKlein::App::Automation
