// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "Automation.hpp"
#include "Connection.hpp"

namespace SlicerKlein::App::Automation {
namespace {
using Names = std::vector<std::string>;
Names keys(const Json& values)
{
    Names names;
    for (auto& it : values.items())
        names.push_back(it.key());
    return names;
}
Json text(size_t max = 128, size_t min = 1) { return {{"type", "string"}, {"maxLength", max}, {"minLength", min}}; }
Json number(double min = -1000, double max = 1000) { return {{"type", "number"}, {"minimum", min}, {"maximum", max}}; }
Json integer(int min = 0, int max = 1000000000) { return {{"type", "integer"}, {"minimum", min}, {"maximum", max}}; }
Json choice(const Names& choices) { return {{"type", "string"}, {"enum", choices}}; }
Json array(Json item, size_t max = 100, size_t min = 0)
{
    return {{"type", "array"}, {"items", std::move(item)}, {"maxItems", max}, {"minItems", min}};
}
Json object(Json properties, Names required = {})
{
    if (properties.is_null())
        properties = Json::object();
    return {{"type", "object"}, {"properties", properties}, {"required", required}, {"additionalProperties", false}};
}
const Json flag = {{"type", "boolean"}}, vec = array(number(), 3, 3), slot = integer(1, 8), dim = number(.001),
           fields = {{"type", "object"}, {"additionalProperties", text(1024, 0)}};
Json describe(Json field, const char* description)
{
    field["description"] = description;
    return field;
}
Json preset(Json field, Json value)
{
    field["default"] = std::move(value);
    return field;
}
const Json alias     = describe(text(35), "Unique batch alias, up to 35 UTF-8 bytes.");
const Json filename  = describe(text(), "Single non-hidden filename in the granted exchange directory.");
const Json geometry  = {{"kind", choice(shapes)},
                        {"width_mm", describe(dim, "X size, outer diameter for round shapes, across flats for hexagons.")},
                        {"length_mm", describe(dim, "Y size for box, round_box, tray, slot and key_tag.")},
                        {"height_mm", describe(dim, "Z size except sphere. A hole always cuts through.")},
                        {"wall_mm", describe(dim, "Tube wall or tray wall and floor.")},
                        {"radius_mm", describe(dim, "Corner radius of round_box only.")},
                        {"hole_mm", describe(dim, "Key tag hole diameter.")}};
const Json lettering = {{"text", text(256)},
                        {"height_mm", preset(dim, 8)},
                        {"depth_mm", preset(dim, 1)},
                        {"style", preset(choice(styles), "bold")}};
const Json placement = {{"side", preset(choice(sides), "top")},
                        {"facet", integer()},
                        {"point_mm", describe(vec, "World XYZ on facet from pick_surface.")},
                        {"offset_x_mm", number()},
                        {"offset_y_mm", number()},
                        {"angle_deg", number(-360, 360)},
                        {"fit", describe(preset(flag, false), "Shrink in the face plane, preserving depth.")}};
const Json page      = {{"offset", integer()}, {"limit", integer(1, 200)}};
const Json paths = {{"slice_id", text()}, {"layer", integer(1)}, {"end_layer", integer(1)}, {"feature", choice(features)}, {"slot", slot}};
Json       plus(Json a, const Json& b)
{
    a.update(b);
    return a;
}
// The same table drives the geometry guide and rejects dimensions the solid would ignore.
const Json& dimensions()
{
    static const Dimensions d;
    static const Json       round = {{"width_mm", d.width}, {"height_mm", d.height}};
    static const Json       box   = plus(round, {{"length_mm", d.length}});
    static const Json       sizes =
        {{"box", box},
         {"round_box", plus(box, {{"radius_mm", d.radius}})},
         {"cylinder", round},
         {"hexagon", round},
         {"slot", box},
         {"cone", round},
         {"tube", plus(round, {{"wall_mm", d.wall}})},
         {"tray", plus(box, {{"wall_mm", d.wall}})},
         {"key_tag", {{"width_mm", KEY_TAG.width}, {"length_mm", KEY_TAG.length}, {"height_mm", KEY_TAG.height}, {"hole_mm", KEY_TAG.hole}}},
         {"sphere", {{"width_mm", d.width}}}};
    return sizes;
}

const Json& guides()
{
    static const Json topics =
        {{"editing",
          {{"guide", "Each edit_preview starts from the committed project. Resend the full batch to revise it. "
                     "Use aliases inside the batch, then draft_id and aliases[name] as target for inspection. "
                     "Review issue, warnings and invalidated before commit. After a conflict inspect and preview again."},
           {"example",
            Json::parse(R"([{"op":"shape","kind":"box","as":"base"},{"op":"hole","target":"base","kind":"cylinder","width_mm":6}])")}}},
         {"geometry",
          {{"guide", "defaults_mm lists accepted dimensions per kind for shape, join, hole and pocket. "
                     "Offsets follow the face's right and up axes. Pick a side or use facet and point_mm. "
                     "For a modifier, assemble solids then change the volume role."},
           {"defaults_mm", dimensions()},
           {"example", Json::parse(R"([{"op":"shape","kind":"box","as":"base"},
                                       {"op":"shape","kind":"cylinder","width_mm":8,"as":"core"},
                                       {"op":"assemble","target":"base","others":["core"]},
                                       {"op":"volume","target":"base","index":1,"role":"modifier","settings":{"wall_loops":"4"}}])")}}},
         {"materials",
          {{"guide", "Check compatible_slots in profiles_list. Extra slots require automatic changes and compatible PLA. "
                     "Assign a slot to a model, volume or painted face. Verify loaded spools in person."},
           {"example", Json::parse(R"([{"op":"shape","kind":"box"},{"op":"shape","kind":"cylinder","slot":2},
                                       {"op":"material","slot":2,"color":"#2080FF"},{"op":"arrange"}])")}}},
         {"files",
          {{"guide", "Check the files grant before import or export. Private workspaces use --root. GTK grants a separate folder. "
                     "Use single non-hidden filenames without links. Exports need new names. project_save writes native .3mf. "
                     "In GTK it saves a copy and leaves the window's unsaved state unchanged."},
           {"max_input_mib", max_input_mib},
           {"export_extensions", export_extensions}}},
         {"slicing",
          {{"guide", "Check issue and commands_require_review. Use slice_start with plate_id or all=true. "
                     "Poll job_status until complete, failed or cancelled. Read message on failure. "
                     "Use current slices[].slice_id with slice_inspect and render_view. Check warning, first and last layers. "
                     "Page using next_offset even for filtered moves."},
           {"example", Json::parse(R"([{"op":"shape","kind":"box"},{"op":"duplicate_plate","name":"Second"}])")}}},
         {"printing",
          {{"guide",
            "Shared GTK window only. Check printing.granted and preview_ready. Use printer_request last then status. "
            "Check can_start_review before print_request_review. Poll review_status. Accepted means started. "
            "Unconfirmed may already be running. Never retry automatically. An immediate start needs a separate one-use grant."}}}};
    return topics;
}

Json operations()
{
    Json all = Json::object();
    auto add = [&](std::string op, std::string description, Json props = Json::object(), Names required = {}) {
        props["op"] = choice({op});
        required.push_back("op");
        all[op]                = object(props, required);
        all[op]["description"] = description;
    };
    auto part = [&](std::string op, std::string description, Json props = Json::object(), Names required = {}) {
        props["target"] = text();
        required.push_back("target");
        add(op, description, props, required);
    };
    Json create = {{"as", alias}, {"name", text()}, {"position_mm", vec}, {"slot", slot}};
    add("shape", "Create a solid at bed center. See geometry for defaults. Key tags are 60 × 18 × 3 with a 5 mm hole.",
        plus(geometry, create), {"kind"});
    add("text", "Freestanding lettering. Height is glyph height, depth is extrusion.", plus(lettering, create), {"text"});
    add("import",
        "Import STL, OBJ, AMF, SVG or ZIP and arrange. "
#ifndef KLEIN_NO_STEP
        "STEP/STP requires slicer-klein-step. "
#endif
        "Alias names first part.",
        {{"path", filename}, {"as", alias}, {"depth_mm", describe(dim, "SVG extrusion only.")}}, {"path"});
    part("replace", "Reload geometry from a named file and preserve transform.", {{"path", filename}}, {"path"});
    for (auto key : {"emboss", "engrave"})
        part(key, "Place lettering on a side (default top) or at facet and point_mm from pick_surface.", plus(lettering, placement),
             {"text"});
    auto tool = plus(geometry, placement);
    part("join", "Raise a solid on a side or picked face.", tool, {"kind"});
    part("pocket", "Cut a recess on a side or picked face. height_mm controls depth.", tool, {"kind"});
    part("hole", "Cut through the model from a side or picked face. Use pocket for a fixed depth.", tool, {"kind"});
    part("transform", "Absolute center XY/bottom Z, XYZ degrees, uniform scale, name, printability and material.",
         {{"position_mm", vec},
          {"rotation_deg", array(number(-360, 360), 3, 3)},
          {"scale", number(.01, 100)},
          {"name", text()},
          {"printable", flag},
          {"slot", slot}});
    part("resize", "Scale world axes, negative values mirror.", {{"factors", vec}}, {"factors"});
    part("orient", "Put a facet or automatically ranked face down.", {{"facet", integer()}});
    part("stack", "Place target on base and check contact.", {{"base", text()}, {"offset_mm", array(number(), 2, 2)}}, {"base"});
    part("duplicate", "Copy onto this or another plate. Arrange after copying.",
         {{"as", alias}, {"count", integer(1, 500)}, {"destination", text()}, {"fill", flag}});
    part("delete", "Remove a model.");
    part("reorder", "Move to zero-based print index.", {{"index", integer()}}, {"index"});
    part("clean", "Remove duplicate and degenerate facets.");
    part("refine", "Subdivide triangles for painting.", {{"levels", integer(1, 6)}});
    part("simplify", "Simplify by tolerance.", {{"tolerance_mm", number(.001, 10)}}, {"tolerance_mm"});
    part("split", "Split disconnected shells and arrange.");
    part("separate", "Separate assembly volumes and arrange.");
    part("cut", "Cut from axis minimum, default midpoint. For equal sections use count alone with axis. Pins require Z.",
         {{"axis", preset(choice({"x", "y", "z"}), "z")},
          {"offset_mm", dim},
          {"pin_mm", number(0, 100)},
          {"count", integer(2, 12)},
          {"keep", preset(choice({"both", "low", "high"}), "both")}});
    for (auto op : {"assemble", "group", "union", "subtract", "intersect"})
        part(op, "Use target as primary and consume listed other models at current transforms.", {{"others", array(text(), 64, 1)}},
             {"others"});
    part("volume", "Edit an assembly volume by zero-based index. Slot zero inherits.",
         {{"index", integer()}, {"delta_mm", vec}, {"role", choice(roles)}, {"name", text()}, {"slot", integer(0, 8)}, {"settings", fields}},
         {"index"});
    part("ear", "Add a first layer adhesion disc at XY.", {{"xy_mm", array(number(), 2, 2)}, {"diameter_mm", dim}}, {"xy_mm"});
    part("paint", "Mark 0 erases, 1/2 enforce/block support, 3/4 place/avoid seam, 5/6 add/block fuzzy skin, 7–14 select slots 1–8.",
         {{"facet", integer()}, {"point_mm", vec}, {"mode", choice(brushes)}, {"mark", integer(0, 14)}, {"radius_mm", number(.1, 100)}},
         {"facet", "mark"});
    part("adaptive", "Compute layer curve within nozzle limits.", {{"fine_mm", dim}, {"coarse_mm", dim}, {"smoothing", integer(0, 10)}},
         {"fine_mm", "coarse_mm"});
    part("curve", "Replace normalized height/thickness pairs. Empty resets.", {{"points", array(array(number(0, 10), 2, 2), 4096)}},
         {"points"});
    part("ranges", "Replace ordered non-overlapping Z override ranges.",
         {{"ranges", array(object({{"low_mm", number(0)}, {"high_mm", dim}, {"settings", fields}}, {"low_mm", "high_mm", "settings"}))}},
         {"ranges"});
    add("arrange", "Arrange active plate. Distribute overflow to new plates if requested.",
        {{"gap_mm", preset(number(0, 100), 6)}, {"rotate", preset(flag, false)}, {"distribute", preset(flag, false)}});
    add("add_plate", "Append and activate a plate.", {{"name", text()}, {"as", alias}});
    add("select_plate", "Set active plate for subsequent operations.", {{"plate_id", text()}}, {"plate_id"});
    add("duplicate_plate", "Clone active plate and activate copy.", {{"name", text()}, {"as", alias}});
    add("remove_plate", "Delete active plate.");
    add("plate", "Rename, lock, change surface or move to zero-based index. Unlock separately.",
        {{"name", text()},
         {"locked", flag},
         {"bed_type", choice({"Textured PEI Plate", "High Temp Plate", "Cool Plate"})},
         {"index", integer(0, 255)}});
    add("profile", "Change printer, process or filament. Machine changes select compatible defaults.",
        {{"machine", text(512)}, {"process", text(512)}, {"filament", text(512)}});
    add("setup", "Load a saved JSON print setup.", {{"path", filename}}, {"path"});
    add("settings", "String values from settings_list. Empty string clears an override. Object scope requires target.",
        {{"scope", choice({"global", "plate", "object"})}, {"target", text()}, {"values", fields}}, {"scope", "values"});
    add("material", "Map a slot to #RRGGBB and/or an additional compatible PLA filament (slots 2–8).",
        {{"slot", slot}, {"color", text(7, 7)}, {"filament", text(512, 0)}}, {"slot"});
    auto order = array(slot, 8);
    add("order", "Set first and later inclusive layer ranges. Include each active slot once.",
        {{"first", order}, {"later", array(object({{"from", integer(2)}, {"to", integer(2)}, {"slots", order}}, {"from", "to", "slots"}))}});
    add("purge", "Tower center and directed flushing volumes.",
        {{"tower_mm", array(number(0), 2, 2)},
         {"matrix", array(object({{"from", slot}, {"to", slot}, {"mm3", integer(0, 1000)}}, {"from", "to", "mm3"}), 56)}});
    add("layer_action", "At Z, slot zero pauses, 1–8 changes tool, code drafts a command requiring native approval. Omit both to clear.",
        {{"z_mm", dim}, {"slot", integer(0, 8)}, {"code", text(4096)}}, {"z_mm"});
    Json scripts = Json::object();
    for (auto& key : Profiles::command_keys)
        scripts[key] = text(65536, 0);
    add("commands", "Draft printer code for human review in Output Settings. Empty value clears.", {{"values", object(scripts)}},
        {"values"});
    add("calibration", "Three labeled plates around a central value.",
        {{"key", choice(calibration)}, {"middle", number(0, 30000)}, {"step", number(.001, 5000)}}, {"key", "middle", "step"});
    return all;
}
// Keep additional detail fields extensible while documenting the stable fields a
// client needs to continue a workflow. Failures use the same data envelope.
Json result_schema(const std::string& name)
{
    const Json id = {{"type", "string"}}, count = {{"type", "integer"}, {"minimum", 0}};
    const Json list = {{"type", "array"}}, record = {{"type", "object"}};
    auto       rows     = [](Json fields) { return Json{{"type", "array"}, {"items", {{"type", "object"}, {"properties", fields}}}}; };
    Json       props    = {{"error", id}};
    Json       variants = Json::array({Json{{"required", {"error"}}}});
    auto       result   = [&](Json fields) {
        if (name != "instances_list" && name != "capabilities")
            fields["workspace_id"] = id;
        props.update(fields);
        variants.push_back({{"required", keys(fields)}});
    };
    if (name != "instances_list")
        props["workspace_id"] = id;
    if (name != "instances_list" && name != "workspace_close" && name != "printer_request") {
        props["document_id"] = id;
        props["generation"]  = count;
    }
    if (name == "project_inspect" || name == "model_inspect" || name == "settings_list" || name == "slice_inspect")
        props["next_offset"] = count;
    if (name == "instances_list")
        result({{"instances", list}});
    else if (name == "instance_attach" || name == "workspace_create")
        result({{"engine_installed", flag},
                {"document_id", id},
                {"generation", count},
                {"live", flag},
                {"write", flag},
                {"files", flag},
                {"printer_review", flag},
                {"unattended_print", flag}});
    else if (name == "workspace_close")
        result({{"closed", flag}});
    else if (name == "capabilities") {
        result({{"operations", record}, {"example", list}, {"workflow", id}, {"topics", list}, {"catalog_version", id}});
        result({{"topic", id}, {"guide", id}});
        props["defaults_mm"]       = record;
        props["export_extensions"] = record;
        props["max_input_mib"]     = count;
        result({{"operations", record},
                {"example", list},
                {"workspace_id", id},
                {"engine_installed", flag},
                {"live", flag},
                {"write", flag},
                {"files", flag},
                {"printer_review", flag},
                {"unattended_print", flag},
                {"printing", object({{"granted", flag},
                                     {"connected", flag},
                                     {"can_query", flag},
                                     {"can_check", flag},
                                     {"can_use_last", flag},
                                     {"preview_ready", flag},
                                     {"unattended_source", choice({"none", "ace", "external"})},
                                     {"requires_approval", flag}},
                                    {"granted"})}});
        result({{"properties", record}, {"required", list}});
    } else if (name == "project_inspect" || name == "edit_preview") {
        Json fields = {{"plates", rows({{"id", id}, {"name", id}, {"models", count}, {"slice_id", id}})},
                       {"models", rows({{"id", id}, {"name", id}, {"slot", count}, {"bounds", record}})},
                       {"active_plate", id},
                       {"plate_id", id},
                       {"machine", id},
                       {"bed_mm", list},
                       {"issue", id},
                       {"commands_require_review", flag}};
        if (name == "edit_preview")
            fields.update(Json{{"draft_id", id}, {"aliases", record}, {"warnings", list}, {"invalidated", list}});
        result(fields);
    } else if (name == "edit_commit")
        result({{"committed", flag}});
    else if (name == "history_move")
        result({{"dirty", flag}});
    else if (name == "project_open" || name == "project_new")
        result({{"active_plate", id}, {"foreign_copy", flag}});
    else if (name == "project_save" || name == "export_file")
        result({{"path", id}, {"bytes", count}, {"copy", flag}});
    else if (name == "profiles_list")
        result({{"machines", list}, {"machine", id}, {"processes", list}, {"filaments", list}});
    else if (name == "model_inspect")
        result({{"id", id}, {"bounds", record}, {"mesh", record}, {"flat_base", flag}});
    else if (name == "settings_list")
        result({{"fields", list}, {"total", count}});
    else if (name == "render_view")
        result({{"frame_id", id},
                {"width_px", count},
                {"height_px", count},
                {"pickable", flag},
                {"center_mm", list},
                {"px_per_mm", {{"type", "number"}}}});
    else if (name == "pick_surface")
        result({{"target", id}, {"facet", count}, {"point_mm", list}, {"normal", list}});
    else if (name == "slice_start")
        result({{"job_id", id}, {"state", choice({"running"})}});
    else if (name == "job_cancel" || name == "job_status")
        result({{"job_id", id},
                {"state", choice({"running", "failed", "cancelled", "complete"})},
                {"percent", count},
                {"message", id},
                {"slices", rows({{"index", count}, {"slice_id", id}, {"current", flag}})}});
    else if (name == "slice_inspect")
        result({{"slice_id", id}, {"layers", count}, {"paths", count}, {"warning", id}, {"items", list}});
    else if (name == "viewer_open") {
        result({{"package_plates", list}});
        result({{"external", flag}, {"slice_id", id}, {"layers", count}});
    } else if (name == "desktop_request")
        result({{"action", id}, {"state", id}});
    else if (name == "desktop_view")
        result({{"plate_id", id}, {"mode", choice({"prepare", "preview"})}});
    else if (name == "printer_request") {
        const Json metric  = {{"type", "number"}};
        auto       metrics = object({{"bed", metric},
                                     {"nozzle", metric},
                                     {"progress", metric},
                                     {"minutes", metric},
                                     {"layer", metric},
                                     {"total", metric},
                                     {"error", {{"type", "integer"}}}});
        auto spool   = object({{"box", count}, {"index", count}, {"material", id}, {"color", id}}, {"box", "index", "material", "color"});
        auto printer = object({{"printer_id", id},
                               {"status", choice({"unavailable", "cloud", "unknown", "idle", "busy", "printing", "paused"})},
                               {"model", id},
                               {"kobra", flag},
                               {"live", flag},
                               {"age_ms", count},
                               {"metrics", metrics},
                               {"slots", {{"type", "array"}, {"items", spool}}},
                               {"job_id", id},
                               {"can_pause", flag},
                               {"can_resume", flag},
                               {"can_stop", flag},
                               {"can_start_review", flag},
                               {"can_start_unattended", flag}},
                              {"printer_id", "status", "model", "kobra", "live", "age_ms", "metrics", "slots", "can_pause", "can_resume",
                               "can_stop", "can_start_review", "can_start_unattended"});
        result({{"printers", array(printer, 16)}});
        result({{"action", id}, {"state", choice({"requested"})}});
    } else if (name == "review_status" || name == "print_request_review" || name == "print_start_unattended")
        result({{"review_id", id},
                {"state", choice({"unavailable", "pending", "dismissed", "transferring", "accepted", "refused", "invalidated", "cancelled",
                                  "unconfirmed"})}});
    else
        throw std::logic_error("Missing result schema for " + name);
    return object({{"data", {{"type", "object"}, {"properties", props}, {"anyOf", variants}}}}, {"data"});
}
Json tools()
{
    Json all = Json::object();
    auto add = [&](std::string name, std::string hint, Json props = Json::object(), Names required = {}, bool writes = false) {
        if (name != "instances_list" && name != "instance_attach" && name != "workspace_create") {
            props["workspace_id"] = text(workspace_id_size, workspace_id_size);
            if (name != "capabilities")
                required.push_back("workspace_id");
        }
        all[name] = {{"name", name},
                     {"description", hint},
                     {"inputSchema", object(props, required)},
                     {"outputSchema", result_schema(name)},
                     {"annotations",
                      {{"readOnlyHint", !writes}, {"openWorldHint", name == "printer_request" || name == "print_request_review"}}}};
    };
    auto change = [&](std::string name, std::string hint, Json props = Json::object(), Names required = {}) {
        props["document_id"]         = text();
        props["expected_generation"] = integer();
        required.insert(required.end(), {"document_id", "expected_generation"});
        add(name, hint, props, required, true);
        all[name]["outputSchema"]["properties"]["data"]["properties"]["error_code"] = {{"type", "string"}};
    };
    auto names = keys(commands());
    add("capabilities",
        "Start here to 3D print, model or slice for Anycubic Kobra printers. Pass op for a schema or topic for a guide. "
        "Include workspace_id for permissions.",
        {{"op", choice(names)}, {"topic", choice(keys(guides()))}});
    all["capabilities"]["inputSchema"]["not"] = {{"required", {"op", "topic"}}};
    add("instances_list", "List open windows with Agent Sharing enabled. This does not request access.");
    add("workspace_create", "Create a private 3D printing project. Keep workspace_id for every project call. Save before closing.",
        {{"machine", text(512)}}, {}, true);
    add("instance_attach", "Request permission in a shared window. Keep the returned workspace_id for each call to that window.",
        {{"instance_id", text(36, 36)}}, {"instance_id"}, true);
    add("workspace_close",
        "Release one workspace and its jobs. Desktop windows stay open. To discard unsaved private changes, "
        "include discard=true, document_id and expected_generation.",
        {{"discard", flag}, {"document_id", text()}, {"expected_generation", integer()}}, {}, true);
    add("project_inspect",
        "Document ID, generation, setup, plates, objects, issues and cached slices. Page through the active or selected plate.",
        plus(page, {{"plate_id", text()}, {"draft_id", text()}}));
    change("project_new", "Replace a clean project with a blank project. Unsaved headless work requires discard=true.",
           {{"machine", text(512)}, {"discard", flag}});
    change("project_open", "Open a native or foreign 3MF from the granted directory. Foreign imports remain copies.",
           {{"path", filename}, {"discard", flag}}, {"path"});
    change("project_save", "Save editable .3mf. GTK saves a copy and stays dirty if edited. Explicit overwrite for native projects only.",
           {{"path", filename}, {"overwrite", flag}}, {"path"});
    change("export_file", "Export geometry, setup or an exact cached slice. Specify slice_id for gcode, package or paths.",
           {{"format", choice(keys(export_extensions))}, {"path", filename}, {"plate_id", text()}, {"target", text()}, {"slice_id", text()}},
           {"format", "path"});
    change("history_move", "Undo or redo one committed edit. Clears slice caches.", {{"direction", choice({"undo", "redo"})}},
           {"direction"});
    add("profiles_list", "Installed machine IDs. Pass machine to include compatible processes and materials.", {{"machine", text(512)}});
    add("settings_list", "Available settings with descriptions, options, ranges, scopes and inherited values. Use search or pagination.",
        plus(page, {{"search", text()},
                    {"draft_id", text()},
                    {"plate_id", text()},
                    {"target", text()},
                    {"volume", integer()},
                    {"z_mm", number(0)}}));
    add("model_inspect", "Measure world bounds, area, volume, mesh defects, modifiers, overrides, facet vertices and painting.",
        plus(page, {{"target", text()}, {"plate_id", text()}, {"draft_id", text()}, {"facets", flag}, {"contact_with", text()}}),
        {"target"});
    change("edit_preview",
           "Preview a full batch from the committed project. See capabilities(op). Use as for a batch alias and target for an ID or alias. "
           "Success replaces the draft. Inspect within ten minutes using draft_id and resolved IDs from aliases.",
           {{"plate_id", text()},
            {"operations", array(Json{{"type", "object"}, {"properties", {{"op", choice(names)}}}, {"required", {"op"}}}, 64, 1)}},
           {"operations"});
    change("edit_commit",
           "Publish a preview as one undo step. Supply a unique operation_id. Review warnings before setting accept_warnings.",
           {{"draft_id", text()}, {"operation_id", text()}, {"accept_warnings", flag}}, {"draft_id", "operation_id"});
    add("render_view",
        "Inline orthographic PNG of a plate, draft, isolated target or actual slice. Slice layers start at one. Use the same frame for "
        "picking.",
        plus(paths, {{"draft_id", text()},
                     {"plate_id", text()},
                     {"target", text()},
                     {"view", choice({"home", "top", "bottom", "left", "right", "front", "back", "orbit"})},
                     {"yaw_deg", number(-360, 360)},
                     {"pitch_deg", number(-90, 90)},
                     {"width_px", integer(128, 1536)},
                     {"height_px", integer(128, 1536)},
                     {"fit_bed", flag},
                     {"zoom", number(.1, 10)},
                     {"center_mm", vec},
                     {"color_by", choice(schemes)},
                     {"events", array(choice(markers), 5)}}));
    add("pick_surface",
        "Pick a visible triangle on the latest model frame. Pixel origin top left. Optional second pixel measures distance.",
        {{"frame_id", text()}, {"x_px", integer()}, {"y_px", integer()}, {"to_px", array(integer(), 2, 2)}}, {"frame_id", "x_px", "y_px"});
    change("slice_start", "Start a cancellable local slice. Poll job_status to collect the result. All populated plates publish together.",
           {{"plate_id", text()}, {"all", flag}});
    add("job_status", "Check latest slice progress and publish matching outputs. Returns slice IDs.", {{"job_id", text()}}, {"job_id"});
    add("job_cancel", "Cancel the named local slice. Does not stop any physical print.", {{"job_id", text()}}, {"job_id"}, true);
    add("slice_inspect", "Layers start at 1, offsets at 0. Use detail=moves for feature or slot filters. Page with next_offset.",
        plus(plus(paths, page), {{"detail", preset(choice({"layers", "moves", "events"}), "layers")}}), {"slice_id"});
    add("viewer_open", "Inspect external .gcode or sliced .3mf. Use package_plate to select an embedded job. Never eligible for printing.",
        {{"path", filename}, {"package_plate", integer(1)}}, {"path"});
    change("print_request_review",
           "Request review for the active slice and a matching LAN printer_id from printer_request. A person checks readiness and starts. "
           "Never retry automatically.",
           {{"slice_id", text()}, {"printer_id", text()}}, {"slice_id", "printer_id"});
    change(
        "print_start_unattended",
        "Start a physical print immediately without a confirmation dialog. Requires explicit one-use permission in GTK. "
        "Use the current Preview and printer_request status with can_start_unattended=true. Poll review_status. Never retry automatically.",
        {{"slice_id", text()}, {"printer_id", text()}}, {"slice_id", "printer_id"});
    all["print_start_unattended"]["annotations"].update(Json{{"openWorldHint", true}, {"destructiveHint", true}, {"idempotentHint", false}});
    add("review_status", "Read the outcome of the latest print request. Accepted means started, not finished.", {{"review_id", text()}},
        {"review_id"});
    auto printer_actions = Json::array(
        {object({{"action", choice({"discover", "check", "last", "history"})}}, {"action"}),
         object({{"action", choice({"status", "refresh", "monitor", "colors"})}, {"printer_id", text()}}, {"action", "printer_id"}),
         object({{"action", choice({"pause", "resume", "stop"})}, {"printer_id", text()}, {"job_id", text()}},
                {"action", "printer_id", "job_id"})});
    Names actions;
    for (auto& variant : printer_actions) {
        variant["properties"]["workspace_id"] = text(workspace_id_size, workspace_id_size);
        variant["required"].push_back("workspace_id");
        for (const auto& action : variant.at("properties").at("action").at("enum"))
            actions.push_back(action.get<std::string>());
    }
    add("printer_request",
        "Shared window with printer permission. Use discover to search LAN, check for configured printers or last for the live or saved "
        "printer. With printer_id use status for a shared watch (age_ms), refresh to reconnect, monitor or colors to open GTK. "
        "For pause, resume or stop supply printer_id and current job_id from status. A person confirms. Use history for local history.",
        {{"action", choice(actions)}, {"printer_id", text()}, {"job_id", text()}}, {"action"}, true);
    all["printer_request"]["inputSchema"]["oneOf"] = std::move(printer_actions);
    change("desktop_view",
           "Switch a shared window to Prepare or a cached Preview. Select models by ID, orbit or focus on a layer. No project edits.",
           {{"plate_id", text()},
            {"mode", choice({"prepare", "preview"})},
            {"selection", array(text(), 128)},
            {"yaw_deg", number(-360, 360)},
            {"pitch_deg", number(-90, 90)},
            {"perspective", flag},
            {"labels", flag},
            {"handles", flag},
            {"zoom", number(.3, 40)},
            {"layer", integer(1)},
            {"end_layer", integer(1)},
            {"color_by", choice(schemes)},
            {"slot", integer(0, 8)},
            {"features", array(choice(features), 5)},
            {"events", array(choice(markers), 5)}});
    add("desktop_request", "Open a named desktop workflow for a person or adjust the shared view.",
        {{"action",
          choice({"open",           "recent",         "save-as", "preferences", "help",     "versions",     "output",       "manage",
                  "calibrate",      "process-copy",   "fit",     "home",        "zoom-in",  "zoom-out",     "shortcuts",    "statistics",
                  "diagnostics",    "toolpaths",      "inspect", "top",         "advanced", "name-setup",   "import-setup", "export-setup",
                  "stl-separate",   "export-all",     "trace",   "close-trace", "left",     "right",        "front",        "back",
                  "bottom-view",    "perspective",    "sidebar", "about",       "organize", "layer-action", "packing",      "plate-options",
                  "object-options", "compare-models", "slots",   "purge",       "order"})}},
        {"action"}, true);
    // Keep all constraints and field hints inline. capabilities already lists each operation's description.
    auto& variants = all["edit_preview"]["inputSchema"]["properties"]["operations"]["items"]["oneOf"];
    for (auto spec : commands()) {
        spec.erase("description");
        variants.push_back(std::move(spec));
    }
    return all;
}
} // namespace
const Json& commands()
{
    static const auto value = operations();
    return value;
}
const Json& catalog()
{
    static const auto value = tools();
    return value;
}
void validate(const Json& schema, const Json& value, const std::string& field)
{
    auto& type = schema.at("type");
    if (type == "object") {
        require(value.is_object(), field + " must be an object");
        if (schema.contains("required"))
            for (auto& key : schema.at("required"))
                require(value.contains(key.get<std::string>()), field + " needs " + key.get<std::string>());
        for (auto& item : value.items()) {
            const auto& k = item.key();
            require(k.find('\0') == k.npos && k.size() <= 128, "Invalid key");
            if (schema.contains("properties") && schema.at("properties").contains(k))
                validate(schema.at("properties").at(k), item.value(), field + "." + k);
            else if (schema.contains("additionalProperties")) {
                auto& other = schema.at("additionalProperties");
                require(other != false, field + " has unknown field " + k);
                if (other.is_object())
                    validate(other, item.value(), field + "." + k);
            }
        }
    } else if (type == "array") {
        require(value.is_array() && value.size() >= schema.at("minItems") && value.size() <= schema.at("maxItems"),
                field + " has invalid length");
        size_t i = 0;
        for (auto& element : value)
            validate(schema.at("items"), element, field + "[" + std::to_string(i++) + "]");
    } else if (type == "string") {
        require(value.is_string(), field + " must be a string");
        auto& s = value.get_ref<const std::string&>();
        require(s.find('\0') == s.npos && s.size() >= schema.value("minLength", 0u) && s.size() <= schema.value("maxLength", 65536u),
                field + " has invalid length or NUL");
        if (schema.contains("enum")) {
            auto& choices = schema.at("enum");
            require(std::find(choices.begin(), choices.end(), value) != choices.end(), field + " must be one of " + choices.dump());
        }
    } else if (type == "boolean")
        require(value.is_boolean(), field + " must be boolean");
    else
        require((type == "number" ? value.is_number() : value.is_number_integer()) &&
                    value.get<double>() >= schema.at("minimum").get<double>() && value.get<double>() <= schema.at("maximum").get<double>(),
                field + " must be " + type.get<std::string>() + " in [" + schema.at("minimum").dump() + ", " + schema.at("maximum").dump() +
                    "]");
}
Json request(const std::string& message)
{
    auto call = Json::parse(message, [](int depth, auto, auto&) {
        require(depth <= 32, "Too deeply nested");
        return true;
    });
    require(call.at("version") == bridge_version, "Unsupported local protocol");
    auto name = call.at("name").get<std::string>();
    require(catalog().contains(name), "Unknown tool");
    auto& args = call.at("arguments");
    validate(catalog().at(name).at("inputSchema"), args, name);
    if (name == "capabilities")
        require(!args.contains("op") || !args.contains("topic"), "Choose either op or topic.");
    if (name == "printer_request") {
        for (const auto& variant : catalog().at(name).at("inputSchema").at("oneOf")) {
            const auto& actions = variant.at("properties").at("action").at("enum");
            if (std::find(actions.begin(), actions.end(), args.at("action")) != actions.end()) {
                validate(variant, args, name);
                break;
            }
        }
    }
    if (name == "edit_preview")
        for (auto& op : args.at("operations")) {
            auto key = op.at("op").get<std::string>();
            validate(commands().at(key), op, key);
            if (op.contains("kind")) {
                const auto& kind    = op.at("kind").get_ref<const std::string&>();
                const auto& allowed = dimensions().at(kind);
                for (auto& field : geometry.items())
                    if (field.key() != "kind" && op.contains(field.key()) && !allowed.contains(field.key()))
                        throw Error(key + ": " + kind + " does not use " + field.key() +
                                    ". Supported dimensions and defaults in mm: " + allowed.dump());
            }
        }
    return call;
}
Json capabilities(const Json& args)
{
    if (args.contains("op"))
        return commands().at(args.at("op").get<std::string>());
    if (args.contains("topic")) {
        auto out     = guides().at(args.at("topic").get<std::string>());
        out["topic"] = args.at("topic");
        return out;
    }
    Json list = Json::object();
    for (auto& entry : commands().items())
        list[entry.key()] = entry.value().at("description");
    return {
        {"catalog_version", catalog_version()},
        {"topics", keys(guides())},
        {"operations", list},
        {"coordinates", "Millimetres, degrees, XY center and bottom Z. Facets, volumes and moves zero based. Layers and filament slots one "
                        "based. Slot 0 inherits in volumes."},
        {"layout", "The bed starts at (0,0,0). New shapes start at bed center. Arrange to clear overlaps. A separate model must sit on the "
                   "bed or on a flat contact. Use assemble for negative or modifier volumes."},
        {"slicing", "Use profiles_list to find installed IDs and settings_list to search accepted string values and scopes. Inspect plate "
                    "issues first. Review actual layer paths for gaps, supports and the first layer. Estimates exclude printer macros."},
        {"limits", "Native projects store meshes. Side features are planar, painting uses whole triangles, cuts use XYZ axes, arrangement "
                   "uses bounding boxes. No vendor cloud or farm functions."},
        {"workflow",
         "Use workspace_create or instance_attach. Pass the returned workspace_id on each project call. Inspect for document_id and "
         "generation. Pass both as document_id and expected_generation to changes. Preview then render draft, "
         "commit with a fresh operation_id. Inspect issues, slice, poll job_status, inspect layers. Save before workspace_close."},
        {"safety", "Commands need approval in Output Settings. Use print_request_review for human approval. Only print_start_unattended "
                   "can use a separate one-start grant. Never retry an uncertain transfer."},
        {"example",
         Json::parse(
             R"([{"op":"shape","kind":"key_tag","as":"tag"},{"op":"emboss","target":"tag","text":"K4","height_mm":8,"depth_mm":1,"offset_x_mm":5},{"op":"arrange"}])")}};
}
} // namespace SlicerKlein::App::Automation
