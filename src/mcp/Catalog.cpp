#include "Automation.hpp"
#include "Connection.hpp"

namespace SlicerKlein::App::Automation {
namespace {
using Names = std::vector<std::string>;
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
           fields    = {{"type", "object"}, {"additionalProperties", text(1024, 0)}};
const Json geometry  = {{"kind", choice(shapes)}, {"width_mm", dim},  {"length_mm", dim}, {"height_mm", dim},
                        {"wall_mm", dim},         {"radius_mm", dim}, {"hole_mm", dim}};
const Json lettering = {{"text", text(256)}, {"height_mm", dim}, {"depth_mm", dim}, {"style", choice(styles)}};
const Json placement =
    {{"side", choice(sides)},          {"facet", integer()}, {"point_mm", vec}, {"offset_x_mm", number()}, {"offset_y_mm", number()},
     {"angle_deg", number(-360, 360)}, {"fit", flag}};
const Json page  = {{"offset", integer()}, {"limit", integer(1, 200)}};
const Json paths = {{"slice_id", text()}, {"layer", integer(1)}, {"end_layer", integer(1)}, {"feature", choice(features)}, {"slot", slot}};
Json       plus(Json a, const Json& b)
{
    a.update(b);
    return a;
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
    Json create = {{"as", text()}, {"name", text()}, {"position_mm", vec}, {"slot", slot}};
    add("shape", "Create a solid at bed center. Width is diameter for round shapes. Key tag defaults to 60 × 18 × 3 with a 5 mm hole.",
        plus(geometry, create), {"kind"});
    add("text", "Freestanding lettering. Height is glyph height, depth is extrusion.", plus(lettering, create), {"text"});
    add("import", "Import STL, OBJ, AMF, SVG or ZIP and arrange. STEP/STP requires slicer-klein-step. Alias names first part.",
        {{"path", text()}, {"as", text()}, {"depth_mm", dim}}, {"path"});
    part("replace", "Reload geometry from a named file and preserve transform.", {{"path", text()}}, {"path"});
    for (auto key : {"emboss", "engrave"})
        part(key, "Place lettering on a side (default top) or at facet and point_mm from pick_surface.", plus(lettering, placement),
             {"text"});
    for (auto key : {"join", "pocket", "hole"})
        part(key, "Apply a shape on a side or picked face. height_mm controls depth. Hole passes through.", plus(geometry, placement),
             {"kind"});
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
         {{"as", text()}, {"count", integer(1, 500)}, {"destination", text()}, {"fill", flag}});
    part("delete", "Remove a model.");
    part("reorder", "Move to zero-based print index.", {{"index", integer()}}, {"index"});
    part("clean", "Remove duplicate and degenerate facets.");
    part("refine", "Subdivide triangles for painting.", {{"levels", integer(1, 6)}});
    part("simplify", "Simplify by tolerance.", {{"tolerance_mm", number(.001, 10)}}, {"tolerance_mm"});
    part("split", "Split disconnected shells and arrange.");
    part("separate", "Separate assembly volumes and arrange.");
    part("cut", "Cut from minimum along axis or divide into equal sections. Optional horizontal pin diameter.",
         {{"axis", choice({"x", "y", "z"})},
          {"offset_mm", dim},
          {"pin_mm", number(0, 100)},
          {"count", integer(2, 12)},
          {"keep", choice({"both", "low", "high"})}});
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
        {{"gap_mm", number(0, 100)}, {"rotate", flag}, {"distribute", flag}});
    add("add_plate", "Append and activate a plate.", {{"name", text()}, {"as", text()}});
    add("select_plate", "Set active plate for subsequent operations.", {{"plate_id", text()}}, {"plate_id"});
    add("duplicate_plate", "Clone active plate and activate copy.", {{"name", text()}, {"as", text()}});
    add("remove_plate", "Delete active plate.");
    add("plate", "Rename, lock, change surface or move to zero-based index. Unlock separately.",
        {{"name", text()},
         {"locked", flag},
         {"bed_type", choice({"Textured PEI Plate", "High Temp Plate", "Cool Plate"})},
         {"index", integer(0, 255)}});
    add("profile", "Change printer, process or filament. Machine changes select compatible defaults.",
        {{"machine", text(512)}, {"process", text(512)}, {"filament", text(512)}});
    add("setup", "Load a saved JSON print setup.", {{"path", text()}}, {"path"});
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
    add("commands", "Draft printer code for human review in Output Settings. Empty value clears.",
        {{"values", {{"type", "object"}, {"additionalProperties", text(65536, 0)}}}}, {"values"});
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
    Json       props    = {{"error", id}};
    Json       variants = Json::array({Json{{"required", {"error"}}}});
    auto       result   = [&](Json fields) {
        Names keys;
        if (name != "instances_list" && name != "capabilities")
            fields["workspace_id"] = id;
        for (auto& it : fields.items())
            keys.push_back(it.key());
        props.update(fields);
        variants.push_back({{"required", keys}});
    };
    if (name != "instances_list")
        props["workspace_id"] = id;
    if (name != "instances_list" && name != "workspace_close" && name != "printer_request") {
        props["document_id"] = id;
        props["generation"]  = count;
    }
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
        result({{"operations", record}, {"example", list}, {"workflow", id}});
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
        Json fields = {{"plates", list}, {"models", list}, {"plate_id", id}, {"machine", id}, {"bed_mm", list}, {"issue", id}};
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
        result({{"job_id", id}, {"state", choice({"running", "failed", "cancelled", "complete"})}, {"percent", count}, {"slices", list}});
    else if (name == "slice_inspect")
        result({{"slice_id", id}, {"layers", count}, {"paths", count}, {"items", list}});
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
    };
    auto names = Names{};
    for (auto& it : commands().items())
        names.push_back(it.key());
    add("capabilities",
        "Units, editing examples and command list. Pass op for its schema. Include workspace_id for permissions and runtime status.",
        {{"op", choice(names)}});
    add("instances_list", "List explicitly shared windows. No window is selected automatically.");
    add("workspace_create", "Create a blank private project. Keep the returned workspace_id for every project call. Save before closing.",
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
           {{"path", text()}, {"discard", flag}}, {"path"});
    change("project_save", "Save an editable .3mf under a new name. Explicit overwrite allowed for native projects.",
           {{"path", text()}, {"overwrite", flag}}, {"path"});
    change("export_file", "Export geometry, setup or an exact cached slice. Specify slice_id for gcode, package or paths.",
           {{"format", choice({"stl", "generic", "vendor", "setup", "gcode", "package", "paths"})},
            {"path", text()},
            {"plate_id", text()},
            {"target", text()},
            {"slice_id", text()}},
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
           "Validate an atomic batch on a copy. Use capabilities(op) for fields. Use as to name outputs, target for an object ID or alias. "
           "Replaces prior draft and expires after ten minutes.",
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
    add("slice_inspect",
        "Estimates, warnings and paged layers, extrusion moves or markers. Layer numbers start at 1. Offsets and path IDs start at 0.",
        plus(plus(paths, page), {{"detail", choice({"layers", "moves", "events"})}}), {"slice_id"});
    add("viewer_open", "Inspect external .gcode or sliced .3mf. Use package_plate to select an embedded job. Never eligible for printing.",
        {{"path", text()}, {"package_plate", integer(1)}}, {"path"});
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
    // Keep operation definitions in one place. The op enum dispatches to
    // disjoint branches, so validating the selected schema is sufficient.
    auto& variants = all["edit_preview"]["inputSchema"]["properties"]["operations"]["items"]["oneOf"];
    for (auto& spec : commands())
        variants.push_back(spec);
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
        }
    return call;
}
Json capabilities(const Json& args)
{
    if (args.contains("op"))
        return commands().at(args.at("op").get<std::string>());
    Json list = Json::object();
    for (auto& entry : commands().items())
        list[entry.key()] = entry.value().at("description");
    return {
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
