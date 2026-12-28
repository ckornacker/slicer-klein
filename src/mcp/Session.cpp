#include "Automation.hpp"
#include "application/Anycubic.hpp"
#include <unistd.h>

namespace SlicerKlein::App::Automation {
namespace {
Json box(const Bounds& b) { return {{"min_mm", xyz(b.min())}, {"max_mm", xyz(b.max())}, {"size_mm", xyz(b.sizes())}}; }
Json model(const Part& part)
{
    return {{"id", part.id},
            {"name", part.name},
            {"position_mm", xyz(part.position)},
            {"rotation_deg", xyz(part.rotation)},
            {"scale", part.scale},
            {"slot", part.slot},
            {"printable", part.printable},
            {"triangles", part.mesh->size() / 3},
            {"bounds", box(part.bounds())},
            {"painted", part.facets.size()},
            {"volumes", part.volumes.size()}};
}
template<class F> void page(Json& out, const Json& a, const char* key, size_t count, F item)
{
    auto   first = a.value("offset", 0u);
    size_t last  = std::min(count, size_t(first) + a.value("limit", 40u));
    auto&  rows  = out[key];
    rows         = Json::array();
    for (size_t i = first; i < last; i++)
        rows.push_back(item(i));
    out["total"] = count;
    if (last < count)
        out["next_offset"] = last;
}
Json summary(const Project& p, const Profiles& profiles, const Json& a, size_t index)
{
    auto& pl  = p.plates[index];
    auto  bed = profiles.machine(p).bed;
    Json  out = {{"machine", p.machine},
                 {"filament", p.filament},
                 {"process", p.process},
                 {"bed_mm", xyz(bed)},
                 {"active_plate", p.plate().id},
                 {"plate_id", pl.id},
                 {"plate_name", pl.name},
                 {"issue", pl.issue(bed)},
                 {"locked", pl.locked},
                 {"surface", pl.bed_type},
                 {"overrides", p.overrides},
                 {"plate_overrides", pl.overrides},
                 {"commands_require_review", !p.commands_approved && (!p.commands.empty() || !pl.custom.empty())},
                 {"first_order", pl.first_order},
                 {"tower_mm", {pl.tower_x, pl.tower_y}},
                 {"changes", pl.changes},
                 {"plates", Json::array()}};
    for (size_t i = 0; i < pl.parts.size(); ++i)
        if (pl.includes(i))
            out["selection"].push_back(pl.parts[i].id);
    for (auto& plate : p.plates)
        out["plates"].push_back({{"id", plate.id}, {"name", plate.name}, {"locked", plate.locked}, {"models", plate.parts.size()}});
    for (auto& r : pl.layer_orders)
        out["later_order"].push_back({{"from", r.from}, {"to", r.to}, {"slots", r.slots}});
    for (auto& [key, v] : pl.purge)
        out["matrix"].push_back({{"from", key / 8 + 1}, {"to", key % 8 + 1}, {"mm3", v}});
    for (auto& [z, code] : pl.custom)
        out["custom_layers_mm"].push_back(z);
    for (auto& [key, code] : p.commands)
        out["command_keys"].push_back(key);
    for (unsigned i = 1; i <= (profiles.supports_slots(p) ? 8u : 1u); ++i)
        out["materials"].push_back({{"slot", i}, {"color", slot_color(p, i)}, {"filament", p.material(i)}});
    page(out, a, "models", pl.parts.size(), [&](size_t i) { return model(pl.parts[i]); });
    return out;
}
Json detail(const Plate& plate, const Json& a)
{
    auto& part       = plate.parts.at(find_part(plate, a.at("target")));
    auto  stats      = analyze(part);
    auto  out        = model(part);
    out["flat_base"] = has_flat_base(part);
    out["mesh"]      = {{"area_mm2", stats.area},
                        {"volume_mm3", stats.volume},
                        {"open_edges", stats.open_edges},
                        {"nonmanifold", stats.nonmanifold},
                        {"degenerate", stats.degenerate}};
    if (a.contains("contact_with")) {
        check_contact(plate.parts.at(find_part(plate, a.at("contact_with"))), part);
        out["contact"] = true;
    }
    out["overrides"] = part.overrides;
    out["curve"]     = part.curve;
    for (auto& range : part.ranges)
        out["ranges"].push_back({{"low_mm", range.low}, {"high_mm", range.high}, {"settings", range.settings}});
    if (a.value("facets", false)) {
        auto  transform = part.transform();
        auto& mesh      = *part.mesh;
        page(out, a, "facets", mesh.size() / 3, [&](size_t i) {
            auto j = 3 * i;
            return Json{{"facet", i},
                        {"vertices_mm", {xyz(transform * mesh[j]), xyz(transform * mesh[j + 1]), xyz(transform * mesh[j + 2])}},
                        {"paint", part.facets.count(i) ? part.facets.at(i) : Paint{}}};
        });
    } else
        page(out, a, "parts", part.volumes.size(), [&](size_t i) {
            auto& v = part.volumes[i];
            return Json{{"index", i},     {"name", v.name},         {"role", roles.at(int(v.role))}, {"triangles", v.triangles},
                        {"slot", v.slot}, {"settings", v.overrides}};
        });
    return out;
}
Json settings(const Profiles& profiles, const Project& p, const Plate& pl, const Json& a)
{
    auto filter = a.value("search", "");
    auto lower  = [](std::string s) {
        for (auto& c : s)
            c = std::tolower(static_cast<unsigned char>(c));
        return s;
    };
    std::vector<Field> matches;
    for (auto& field : profiles.fields(p))
        if (lower(field.key + " " + field.label + " " + field.group).find(lower(filter)) != std::string::npos)
            matches.push_back(field);
    auto base = p;
    base.overrides.clear();
    const Part* part = a.contains("target") ? &pl.parts.at(find_part(pl, a.at("target"))) : nullptr;
    require(part || (!a.contains("volume") && !a.contains("z_mm")), "Specify target.");
    Json out;
    page(out, a, "fields", matches.size(), [&](size_t i) {
        auto&       f        = matches[i];
        auto&       key      = f.key;
        auto        original = profiles.value(base, key);
        auto        value    = original;
        std::string origin   = "preset";
        auto        layer    = [&](const Properties& edits, const char* scope) {
            if (edits.count(key)) {
                value  = edits.at(key);
                origin = scope;
            }
        };
        layer(p.overrides, "global");
        layer(pl.overrides, "plate");
        if (part) {
            layer(part->overrides, "object");
            if (a.contains("volume"))
                layer(part->volumes.at(a.at("volume").get<size_t>()).overrides, "volume");
            if (a.contains("z_mm"))
                for (auto& range : part->ranges)
                    if (a.at("z_mm") >= range.low && a.at("z_mm") < range.high)
                        layer(range.settings, "range");
        }
        return Json{{"key", key},
                    {"group", f.group},
                    {"label", f.label},
                    {"tip", f.tip},
                    {"minimum", f.minimum},
                    {"maximum", f.maximum},
                    {"step", f.step},
                    {"options", f.options},
                    {"default", original},
                    {"effective", value},
                    {"origin", origin},
                    {"plate", Profiles::plate_field(key)},
                    {"object", Profiles::object_field(key)}};
    });
    return out;
}
Json inspect_slice(const Result& r, const Json& a)
{
    Json out   = {{"slice_id", a.at("slice_id")},
                  {"machine", r.machine},
                  {"bounds", box(r.extent)},
                  {"layers", r.layers.size()},
                  {"paths", r.paths.size()},
                  {"duration", r.duration},
                  {"grams", r.grams},
                  {"warning", r.warning},
                  {"cost", r.cost},
                  {"changes", r.changes},
                  {"weights", r.weights},
                  {"seconds_by_feature", r.seconds},
                  {"features", features},
                  {"filament_mm", r.filament_mm},
                  {"package", bool(r.package)}};
    auto first = a.value("layer", 1u);
    auto last  = a.value("end_layer", a.contains("layer") ? size_t(first) : r.layers.size());
    require(first <= last && last <= r.layers.size(), "Invalid layer interval.");
    auto detail = a.value("detail", "layers");
    if (detail == "layers") {
        page(out, a, "items", last - first + 1, [&](size_t i) {
            size_t n     = first + i - 1;
            auto&  layer = r.layers[n];
            return Json{{"layer", n + 1},
                        {"z_mm", layer.z},
                        {"seconds", layer.seconds},
                        {"first_path", n ? r.layers[n - 1].end : 0},
                        {"end_exclusive", layer.end}};
        });
    } else {
        auto& rows  = out["items"];
        rows        = Json::array();
        auto limit  = a.value("limit", 40u);
        auto offset = a.value("offset", 0u);
        if (detail == "moves") {
            size_t i = (first == 1 ? 0 : r.layers[first - 2].end) + offset, end = r.layers[last - 1].end;
            size_t layer = first;
            for (; i < end && rows.size() < limit; ++i) {
                auto& path    = r.paths[i];
                auto& feature = features.at(int(path.feature));
                if ((a.contains("slot") && a.at("slot") != path.slot) || (a.contains("feature") && a.at("feature") != feature))
                    continue;
                while (layer < last && i >= r.layers[layer - 1].end)
                    ++layer;
                rows.push_back(
                    {{"path", i},
                     {"layer", layer},
                     {"start_mm", xyz(path.start)},
                     {"end_mm", xyz(path.end)},
                     {"slot", path.slot},
                     {"feature", feature},
                     {"width_mm", path.width},
                     {"height_mm", path.height},
                     {"speed_mm_s", path.speed},
                     {"flow_mm3_s", path.flow()},
                     {"temperature_c", path.temperature},
                     {"fan", path.fan},
                     {"gcode_offset", path.offset},
                     {"line", r.gcode.substr(path.offset, std::min<size_t>(512, r.gcode.find('\n', path.offset) - path.offset))}});
            }
            if (i < end)
                out["next_offset"] = i - (first == 1 ? 0 : r.layers[first - 2].end);
        } else {
            size_t i = offset;
            for (; i < r.events.size() && rows.size() < limit; ++i) {
                auto& e = r.events[i];
                if (e.layer < first)
                    continue;
                if (e.layer > last)
                    break;
                rows.push_back({{"event", i},
                                {"type", markers.at(int(e.type))},
                                {"from_mm", xyz(e.from)},
                                {"to_mm", xyz(e.to)},
                                {"path", e.path},
                                {"layer", e.layer}});
            }
            if (i < r.events.size() && r.events[i].layer <= last)
                out["next_offset"] = i;
        }
    }
    return out;
}
std::string extension(const fs::path& path)
{
    std::string ext = path.extension();
    for (char& c : ext)
        c = std::tolower(static_cast<unsigned char>(c));
    return ext;
}
} // namespace
std::string Session::identify(const std::shared_ptr<Result>& result)
{
    for (auto it = ids.begin(); it != ids.end();) {
        auto current = it->second.lock();
        if (current == result)
            return it->first;
        if (!current)
            it = ids.erase(it);
        else
            ++it;
    }
    auto id = session_id();
    ids.emplace(id, result);
    return id;
}
std::shared_ptr<Result> Session::lookup(const std::string& id, const Results& results)
{
    if (ids.count(id)) {
        auto ptr = ids.at(id).lock();
        if (ptr && ptr == external)
            return ptr;
        for (auto& [i, r] : results)
            if (ptr && r == ptr)
                return ptr;
    }
    throw Error("Slice unavailable or invalidated. Inspect the project again.");
}
Json Session::execute(const Json& call, History& history, Results& results)
{
    try {
        auto data = run(call, history, results);
        if (!data.contains("generation")) {
            data["document_id"] = history.document_id();
            data["generation"]  = history.generation();
        }
        return data;
    } catch (const std::exception& e) {
        return {{"error", e.what()}, {"document_id", history.document_id()}, {"generation", history.generation()}};
    }
}
Json Session::run(const Json& call, History& h, Results& results)
{
    require(!stop, "Cancelled");
    auto  name = call.at("name").get<std::string>();
    auto& a    = call.at("arguments");
    auto& p    = h.project;
    if (name == "capabilities") {
        auto out              = capabilities(a);
        out["live"]           = live;
        out["write"]          = writable;
        out["files"]          = !root.empty();
        out["printer_review"] = printers;
        if (!a.contains("op"))
            out["printing"] = {{"granted", printers}};
        out["engine_installed"] = access(Anycubic::engine().c_str(), X_OK) == 0;
        return out;
    }
    if (name == "edit_commit" && receipts.count(a.at("operation_id").get<std::string>())) {
        auto& item = receipts.at(a.at("operation_id").get<std::string>());
        require(a.at("document_id") == h.document_id(), "Document changed. Inspect again.");
        require(item.first == a, "Operation ID already used with different arguments.");
        return item.second;
    }
    if (a.contains("expected_generation")) {
        require(writable || (printers && name == "print_request_review"), "This session has read-only access.");
        require(a.at("document_id") == h.document_id() && a.at("expected_generation") == h.generation(),
                "Stale document or generation. Inspect and preview again.");
    }
    if (draft && (draft->generation != h.generation() || Clock::now() - draft->created > std::chrono::minutes(10)))
        draft.reset();
    auto plate_index   = [&](const Project& doc) { return a.contains("plate_id") ? find_plate(doc, a.at("plate_id")) : doc.active; };
    auto draft_project = [&](std::string id) -> const Project& {
        if (id.empty())
            return p;
        require(draft && draft->id == id, "Expired draft. Preview again.");
        return draft->project;
    };
    if (name == "profiles_list") {
        Json out = {{"machines", Json::array()}};
        for (auto& [key, m] : profiles->machines())
            out["machines"].push_back({{"machine", key}, {"bed_mm", xyz(m.bed)}, {"nozzle", m.nozzle}});
        auto  setup             = profiles->defaults(a.value("machine", p.machine));
        auto& m                 = profiles->machine(setup);
        out["machine"]          = m.name;
        out["processes"]        = m.processes;
        out["filaments"]        = m.filaments;
        out["layer_range_mm"]   = {m.minimum, m.maximum};
        out["compatible_slots"] = profiles->compatible_slots(a.contains("machine") ? setup : p);
        return out;
    }
    if (name == "settings_list") {
        auto& doc = draft_project(a.value("draft_id", ""));
        return settings(*profiles, doc, doc.plates.at(plate_index(doc)), a);
    }
    if (name == "project_inspect" || name == "model_inspect" || name == "render_view") {
        auto& doc   = draft_project(a.value("draft_id", ""));
        auto  index = plate_index(doc);
        if (name == "model_inspect")
            return detail(doc.plates.at(index), a);
        if (name == "render_view") {
            auto output = a.contains("slice_id") ? lookup(a.at("slice_id"), results) : nullptr;
            require(!output || (!a.contains("draft_id") && !a.contains("target")), "Choose a slice or a model.");
            Frame next;
            next.generation  = h.generation();
            next.plate       = index;
            next.draft       = a.value("draft_id", "");
            auto data        = next.render(a, doc, profiles->machine(doc).bed, output.get(), stop);
            data["plate_id"] = doc.plates[index].id;
            if (output) {
                data.erase("plate_id");
                for (auto& [i, item] : results)
                    if (item == output)
                        data["plate_id"] = doc.plates.at(i).id;
            }
            if (output) {
                data["slice_id"] = a.at("slice_id");
                frame.id.clear();
            } else
                frame = next;
            return data;
        }
        auto out        = summary(doc, *profiles, a, index);
        out["dirty"]    = h.dirty();
        out["can_undo"] = h.can_undo();
        out["can_redo"] = h.can_redo();
        for (auto& [i, r] : results)
            if (doc.same_slice(p, i))
                out["plates"][i]["slice_id"] = identify(r);
        return out;
    }
    if (name == "pick_surface") {
        require(a.at("frame_id") == frame.id && frame.generation == h.generation(), "Stale or non-model frame. Render again.");
        return frame.pick(a, draft_project(frame.draft));
    }
    if (name == "edit_preview") {
        auto next            = std::make_unique<Draft>();
        next->generation     = h.generation();
        next->project        = p;
        next->project.active = plate_index(p);
        next->apply(a.at("operations"), *profiles, root, stop);
        auto out           = summary(next->project, *profiles, a, next->project.active);
        out["invalidated"] = Json::array();
        for (auto& [i, r] : results)
            if (!next->project.same_slice(p, i))
                out["invalidated"].push_back(identify(r));
        out["aliases"]  = next->aliases;
        out["draft_id"] = next->id;
        out["warnings"] = next->warnings;
        require(!stop, "Cancelled");
        draft = std::move(next);
        return out;
    }
    if (name == "edit_commit") {
        require(draft && a.at("draft_id") == draft->id, "Draft expired or replaced.");
        require(draft->warnings.empty() || a.value("accept_warnings", false), "Review and accept draft warnings first.");
        require(!stop, "Cancelled");
        commit_edit(h, results, std::move(draft->project));
        draft.reset();
        Json out = {{"committed", true}, {"document_id", h.document_id()}, {"generation", h.generation()}};
        if (receipts.size() >= 64)
            receipts.erase(receipts.begin());
        receipts.emplace(a.at("operation_id").get<std::string>(), std::make_pair(a, out));
        return out;
    }
    if (name == "history_move") {
        bool undo = a.at("direction") == "undo";
        require(undo ? h.can_undo() : h.can_redo(), "No such history entry.");
        require(!stop, "Cancelled");
        if (undo)
            h.undo();
        else
            h.redo();
        results.clear();
        return {{"dirty", h.dirty()}};
    }
    if (name == "project_new" || name == "project_open") {
        require(!h.dirty() || (!live && a.value("discard", false)), "Save unsaved work before replacing the document.");
        auto next = a.contains("machine") ? profiles->defaults(a.at("machine")) : profiles->defaults();
        bool copy = false;
        if (name == "project_open") {
            File input(root, a.at("path"), true);
            require(extension(input.path) == ".3mf", "Choose a 3MF project.");
            auto doc = open_project(input.path, next, profiles.get());
            profiles->validate(doc.project);
            copy = doc.format != ProjectFormat::Native;
            next = std::move(doc.project);
        }
        require(!stop, "Cancelled");
        h.open(std::move(next));
        if (copy)
            h.commit(p);
        results.clear();
        draft.reset();
        external.reset();
        receipts.clear();
        return {{"active_plate", p.plate().id}, {"foreign_copy", copy}};
    }
    if (name == "project_save" || name == "export_file") {
        File output(root, a.at("path"), false);
        auto format = a.value("format", "native");
        auto ext    = format == "stl"   ? ".stl" :
                      format == "gcode" ? ".gcode" :
                      format == "paths" ? ".obj" :
                      format == "setup" ? ".json" :
                                          ".3mf";
        require(extension(output.path) == ext, std::string("Expected extension ") + ext);
        if (format == "native" || format == "generic" || format == "vendor")
            save_project(output.path, p, format == "generic", format == "vendor" ? profiles.get() : nullptr);
        else if (format == "setup")
            profiles->save_setup(p, output.path);
        else if (format == "stl") {
            auto&             pl    = p.plates.at(plate_index(p));
            std::vector<Part> parts = a.contains("target") ? std::vector<Part>{pl.parts.at(find_part(pl, a.at("target")))} : pl.parts;
            require(!parts.empty() && std::none_of(parts.begin(), parts.end(), [](auto& item) { return item.has_modifiers(); }),
                    "Select geometry without modifiers.");
            write_stl(output.path, merged_mesh(parts), &stop);
        } else {
            auto r = lookup(a.at("slice_id"), results);
            if (format == "gcode")
                export_gcode(output.path, *r);
            else if (format == "paths")
                export_paths(output.path, *r);
            else
                export_package(output.path, *r);
        }
        bool overwrite = a.value("overwrite", false);
        if (overwrite && fs::exists(root / output.path.filename())) {
            File input(root, a.at("path"), true);
            require(open_project(input.path, profiles->defaults(), profiles.get()).format == ProjectFormat::Native,
                    "Keep the original foreign project. Save a copy.");
        }
        require(!stop, "Cancelled");
        auto bytes = fs::file_size(output.path);
        output.publish(root, overwrite);
        if (format == "native" && !live)
            h.mark_saved();
        return {{"path", a.at("path")}, {"bytes", bytes}, {"copy", live || format != "native"}};
    }
    if (name == "viewer_open") {
        File input(root, a.at("path"), true);
        if (extension(input.path) == ".3mf") {
            auto choices = package_plates(input.path);
            require(!choices.empty(), "No printable jobs in package.");
            if (!a.contains("package_plate") && choices.size() > 1)
                return {{"package_plates", choices}};
            external = std::make_shared<Result>(read_package(input.path, a.value("package_plate", choices.front()), stop));
        } else {
            require(extension(input.path) == ".gcode", "Expected .gcode or .3mf");
            external = std::make_shared<Result>(read_gcode(input.path, stop));
        }
        return {{"slice_id", identify(external)}, {"layers", external->layers.size()}, {"external", true}};
    }
    if (name == "slice_inspect")
        return inspect_slice(*lookup(a.at("slice_id"), results), a);
    if (name == "slice_start") {
        require(!job || job->state != "running", "Collect the current job with job_status first.");
        auto next        = std::make_unique<Job>();
        next->document   = h.document_id();
        next->generation = h.generation();
        next->snapshot   = p;
        std::vector<size_t> indices;
        if (a.value("all", false)) {
            require(!a.contains("plate_id"), "Choose all or one plate.");
            for (size_t i = 0; i < p.plates.size(); i++)
                if (!p.plates[i].parts.empty())
                    indices.push_back(i);
        } else
            indices.push_back(plate_index(p));
        require(!indices.empty(), "No populated plates.");
        next->future = std::async(std::launch::async, [task = next.get(), profiles = profiles, indices] {
            Results batch;
            auto    snapshot = task->snapshot;
            for (auto index : indices) {
                snapshot.active = index;
                auto update     = [&](int percent, std::string) {
                    task->percent = int((batch.size() * 100 + std::clamp(percent, 0, 100)) / indices.size());
                };
                batch[index] = std::make_shared<Result>(slice(*profiles, snapshot, Anycubic::engine(), task->cancel, update));
            }
            return batch;
        });
        job          = std::move(next);
        return {{"job_id", job->id}, {"state", "running"}};
    }
    if (name == "job_cancel" || name == "job_status") {
        require(job && a.at("job_id") == job->id, "Unknown job.");
        if (name == "job_cancel" && job->state == "running")
            job->cancel = true;
        if (job->state == "running" && job->future.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            try {
                auto batch = job->future.get();
                require(!job->cancel, "Cancelled");
                require(h.document_id() == job->document && h.generation() == job->generation,
                        "Document changed since slicing started. Slice again.");
                for (auto& [i, r] : batch)
                    require(p.same_slice(job->snapshot, i) && p.plates[i].id == job->snapshot.plates[i].id,
                            "Slice inputs changed. Slice again.");
                auto next = results;
                for (auto& [i, r] : batch) {
                    next[i]         = r;
                    job->outputs[i] = identify(r);
                }
                results.swap(next);
                job->state   = "complete";
                job->percent = 100;
            } catch (const std::exception& e) {
                job->state = job->cancel ? "cancelled" : "failed";
                job->error = e.what();
            }
            job->snapshot = Project{};
        }
        Json out = {{"job_id", job->id},
                    {"state", job->state},
                    {"percent", job->percent.load()},
                    {"message", job->error},
                    {"slices", Json::array()}};
        for (auto& [i, id] : job->outputs)
            out["slices"].push_back({{"index", i}, {"slice_id", id}, {"current", results.count(i) && identify(results.at(i)) == id}});
        return out;
    }
    require(live && desktop, "Attach to a shared desktop window first.");
    if (name == "print_request_review" || name == "printer_request" || name == "review_status") {
        require(printers, "Printer requests have not been granted in this window.");
        if (name == "print_request_review") {
            auto output = lookup(a.at("slice_id"), results);
            require(output != external && results.count(p.active) && results.at(p.active) == output && output->machine == p.machine &&
                        profiles->machine(p).model == "Anycubic Kobra 4",
                    "Select the active Kobra 4 project slice. External jobs cannot be printed.");
        }
    } else
        require((name == "desktop_request" || name == "desktop_view") && writable, "Desktop access not granted.");
    return desktop(name, a);
}
} // namespace SlicerKlein::App::Automation
