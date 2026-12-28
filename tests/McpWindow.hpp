// Included by UITests.cpp so these cases use its isolated config, Wayland
// harness and the non-networking MockPrinter.py beside gnome_ui_tests.
void exercise_mcp(Window& w)
{
    using Json = nlohmann::json;
    using namespace std::chrono_literals;
    // Every new window action needs either an explicit workflow in the catalogue
    // or a decision to implement it through a typed operation or keep it local.
    auto tools   = Json::parse(App::Automation::definitions());
    auto actions = tools.at("desktop_request").at("inputSchema").at("properties").at("action").at("enum").get<std::set<std::string>>();
    auto group   = G_ACTION_GROUP(w.window());
    for (auto& action : actions)
        require(g_action_group_has_action(group, action.c_str()), "Missing desktop workflow " + action);
    const std::set<std::string> typed = {"add-plate",
                                         "labels",
                                         "handles",
                                         "arrange",
                                         "assemble",
                                         "auto-orient",
                                         "cancel",
                                         "center",
                                         "clean",
                                         "combine",
                                         "copies",
                                         "copy",
                                         "cut-selection",
                                         "delete",
                                         "details",
                                         "drop-bed",
                                         "duplicate",
                                         "duplicate-plate",
                                         "ear",
                                         "earlier",
                                         "emboss",
                                         "export",
                                         "export-package",
                                         "first-plate",
                                         "generic",
                                         "hole",
                                         "lay-flat",
                                         "lettering",
                                         "lock",
                                         "measure",
                                         "new",
                                         "paint",
                                         "parts",
                                         "paste",
                                         "place-on",
                                         "plane-cut",
                                         "print",
                                         "printers",
                                         "redo",
                                         "refine",
                                         "reload",
                                         "remove-plate",
                                         "replace",
                                         "reset",
                                         "resize",
                                         "rotate",
                                         "sample",
                                         "save",
                                         "select-all",
                                         "separate",
                                         "shape",
                                         "simplify",
                                         "slice",
                                         "slice-all",
                                         "split",
                                         "stl-all",
                                         "stl-selected",
                                         "undo",
                                         "variable-layers",
                                         "vendor"};
    const std::set<std::string> local = {"share-agent", "save-setup"};
    g_auto(GStrv) registered          = g_action_group_list_actions(group);
    for (auto item = registered; *item; ++item)
        require(actions.count(*item) + typed.count(*item) + local.count(*item) == 1,
                std::string("Unmapped or ambiguous window action ") + *item);
    auto exchange = App::fs::path(g_get_user_config_dir()) / "exchange";
    App::fs::create_directories(exchange);
    App::Automation::Connection connection("");
    auto                        act = [&](const char* action) {
        g_action_group_activate_action(G_ACTION_GROUP(w.window()), action, nullptr);
        pump(420);
    };
    auto visible = [&]() { return adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(w.window())); };
    auto invoke  = [&](std::string name, Json args = Json::object()) {
        return std::async(std::launch::async, [&, name, args] {
            return Json::parse(connection.invoke(Json{{"version", 1}, {"name", name}, {"arguments", args}}.dump()));
        });
    };
    auto collect = [&](std::future<Json> pending, bool fail = false) {
        for (int i = 0; i < 1000 && pending.wait_for(0ms) != std::future_status::ready; ++i)
            pump(10);
        if (pending.wait_for(0ms) != std::future_status::ready)
            connection.cancel();
        auto reply = pending.get();
        require(reply.contains("error") == fail, reply.dump().substr(0, 512));
        return reply;
    };
    auto call     = [&](std::string name, Json args = Json::object(), bool fail = false) { return collect(invoke(name, args), fail); };
    auto revision = [](const Json& p) { return Json{{"document_id", p.at("document_id")}, {"expected_generation", p.at("generation")}}; };
    act("share-agent");
    require(visible() && ADW_IS_ALERT_DIALOG(visible()), "Missing sharing ID");
    auto id = std::string(adw_alert_dialog_get_body(ADW_ALERT_DIALOG(visible())));
    id      = id.substr(id.find_last_of('\n') + 1);
    adw_dialog_close(visible());
    pump(500);
    auto instances = call("instances_list").at("instances");
    require(std::find(instances.begin(), instances.end(), id) != instances.end(), "Missing shared window");
    auto pair = [&](bool grant) {
        auto pending = invoke("instance_attach", {{"instance_id", id}});
        pump(650);
        auto dialog = visible();
        if (!dialog) {
            connection.cancel();
            throw std::runtime_error("Missing pairing request");
        }
        auto edits   = row(GTK_WIDGET(dialog), "Edit and slice projects");
        auto printer = row(GTK_WIDGET(dialog), "Request LAN checks and printer dialogs");
        require(edits && printer && !adw_switch_row_get_active(ADW_SWITCH_ROW(edits)) && !adw_switch_row_get_active(ADW_SWITCH_ROW(printer)),
                "Unsafe grants");
        if (grant) {
            adw_switch_row_set_active(ADW_SWITCH_ROW(edits), true);
            adw_switch_row_set_active(ADW_SWITCH_ROW(printer), true);
            capture(w, "agent-permissions");
            auto directory = row(GTK_WIDGET(dialog), "Exchange directory (optional)");
            require(directory && GTK_IS_EDITABLE(directory), "Missing directory grant");
            gtk_editable_set_text(GTK_EDITABLE(directory), exchange.c_str());
        }
        gtk_widget_activate(adw_dialog_get_default_widget(dialog));
        auto permissions = collect(std::move(pending));
        require(permissions.at("live") && permissions.at("write") == grant && permissions.at("printer_review") == grant,
                "Unexpected grants");
        pump(550);
    };
    pair(false);
    auto p              = call("project_inspect");
    auto input          = revision(p);
    input["operations"] = Json::parse(R"([{"op":"shape","kind":"key_tag"}])");
    call("edit_preview", input, true);
    call("printer_request", {{"action", "discover"}}, true);
    call("instance_attach");
    pump(400);
    pair(true);
    auto draft = call("edit_preview", input);
    require(w.project().plate().parts.empty(), "Preview changed live state");
    auto commit            = revision(p);
    commit["draft_id"]     = draft.at("draft_id");
    commit["operation_id"] = "ui";
    act("sample");
    call("edit_commit", commit, true);
    act("undo");
    require(w.project().plate().parts.empty(), "Undo did not restore empty scene");
    call("edit_commit", commit, true);
    p = call("project_inspect");
    input.update(revision(p));
    draft = call("edit_preview", input);
    commit.update(revision(p));
    commit["draft_id"] = draft.at("draft_id");
    p                  = call("edit_commit", commit);
    require(w.project().plate().parts.size() == 1, "Missing live change");
    require(call("edit_commit", commit) == p, "Non-idempotent commit");
    auto save    = revision(p);
    save["path"] = "copy.3mf";
    require(call("project_save", save).at("copy") && App::fs::is_regular_file(exchange / "copy.3mf") && call("project_inspect").at("dirty"),
            "Saving a copy changed the live document binding");
    call("project_open", save, true);
    call("desktop_request", {{"action", "print"}}, true);
    call("desktop_request", {{"action", "share-agent"}}, true);
    auto job = call("slice_start", revision(p));
    Json result;
    for (int i = 0; i < 500; ++i) {
        result = call("job_status", {{"job_id", job.at("job_id")}});
        if (result.at("state") != "running")
            break;
        pump(80);
    }
    require(result.at("state") == "complete" && w.preview(), "Live slice failed " + result.dump());
    auto view         = revision(p);
    view["mode"]      = "prepare";
    view["labels"]    = true;
    view["handles"]   = true;
    view["selection"] = {w.project().plate().parts.front().id};
    call("desktop_view", view);
    for (auto key : {"labels", "handles"}) {
        g_autoptr(GVariant) value = g_action_group_get_action_state(group, key);
        require(value && g_variant_get_boolean(value), "Missing prepare overlay");
    }
    require(!gtk_widget_get_visible(w.widget("layer-bar")), "Prepare did not hide the layer bar");
    view["mode"]      = "preview";
    view["layer"]     = 3;
    view["end_layer"] = 6;
    view["color_by"]  = "slot";
    call("desktop_view", view);
    require(gtk_widget_get_visible(w.widget("layer-bar")) && gtk_range_get_value(GTK_RANGE(w.get("layers"))) == 6,
            "Preview interval not set");
    auto reports = call("printer_request", {{"action", "discover"}});
    require(reports.dump().find("192.168.") == std::string::npos && !reports.at("printers").front().contains("device"),
            "Leaked printer details");
    auto print          = revision(p);
    print["printer_id"] = reports.at("printers").front().at("printer_id");
    print["slice_id"]   = "old";
    call("print_request_review", print, true);
    print["slice_id"] = result.at("slices").front().at("slice_id");
    auto review       = call("print_request_review", print);
    pump(500);
    auto sent = App::fs::path(g_get_user_config_dir()) / "sent.gcode";
    require(review.at("state") == "pending" && visible() && !App::fs::exists(sent), "Review started printer");
    auto start = button_named(GTK_WIDGET(visible()), "Start Print");
    require(start && !gtk_widget_is_sensitive(start), "Start enabled before readiness");
    adw_dialog_close(visible());
    pump(520);
    auto status = [&] { return call("review_status", {{"review_id", review.at("review_id")}}).at("state").get<std::string>(); };
    require(status() == "dismissed" && !App::fs::exists(sent), "Dismissal was not recorded");
    review = call("print_request_review", print);
    pump(500);
    auto dialog = GTK_WIDGET(visible());
    require(dialog, "No second review");
    auto ready = row(dialog, "Bed clear, nozzle and spools checked");
    adw_switch_row_set_active(ADW_SWITCH_ROW(ready), true);
    adw_combo_row_set_selected(ADW_COMBO_ROW(descendant(dialog, ADW_TYPE_COMBO_ROW)), 1);
    start = button_named(dialog, "Start Print");
    require(gtk_widget_is_sensitive(start) && gtk_widget_activate(start), "Simulator readiness failed");
    pump(500);
    wait(w);
    std::ifstream received(sent, std::ios::binary);
    require(status() == "accepted" && std::string(std::istreambuf_iterator<char>(received), {}) == w.preview()->gcode,
            "Simulator did not receive reviewed bytes");
    adw_dialog_close(visible());
    pump(550);
    auto refresh = call("printer_request", {{"action", "status"}, {"printer_id", print.at("printer_id")}});
    require(refresh.at("printers").front().at("printer_id") == print.at("printer_id"), "Lost printer identity");
    call("printer_request", {{"action", "camera"}, {"printer_id", print.at("printer_id")}});
    pump(800);
    require(visible() && descendant(GTK_WIDGET(visible()), GTK_TYPE_PICTURE), "Missing simulated camera");
    adw_dialog_close(visible());
    pump(550);
    adw_dialog_close(visible());
    pump(550);
    auto control = sent.parent_path() / "control";
    call("printer_request", {{"action", "pause"}, {"printer_id", print.at("printer_id")}});
    pump(550);
    require(ADW_IS_ALERT_DIALOG(visible()) && !App::fs::exists(control), "Pause bypassed confirmation");
    adw_dialog_close(visible());
    pump(550);
    require(!App::fs::exists(control), "Dismissal sent printer control");
    adw_dialog_close(visible());
    pump(550);
    act("share-agent");
    call("project_inspect", Json::object(), true);
    require(!call("instance_attach").at("live").get<bool>(), "Failed to detach");
}
