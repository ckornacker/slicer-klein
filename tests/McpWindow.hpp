// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// Included by UITests.cpp so these cases use its isolated config, Wayland
// harness and injected, in-memory printer.
void exercise_mcp(Window& w, Test::MockPrinter& lan)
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
    const std::set<std::string> typed =
        {"add-plate",    "labels",         "handles",     "arrange",         "assemble", "auto-orient",   "cancel",
         "center",       "clean",          "combine",     "copies",          "copy",     "cut-selection", "delete",
         "details",      "drop-bed",       "duplicate",   "duplicate-plate", "ear",      "earlier",       "emboss",
         "export",       "export-package", "first-plate", "generic",         "hole",     "lay-flat",      "lettering",
         "lock",         "measure",        "new",         "paint",           "parts",    "paste",         "place-on",
         "plane-cut",    "print",          "printers",    "printer-status",  "redo",     "refine",        "reload",
         "remove-plate", "replace",        "reset",       "resize",          "rotate",   "sample",        "save",
         "select-all",   "separate",       "shape",       "simplify",        "slice",    "slice-all",     "split",
         "stl-all",      "stl-selected",   "undo",        "variable-layers", "vendor"};
    const std::set<std::string> local = {"share-agent", "save-setup"};
    g_auto(GStrv) registered          = g_action_group_list_actions(group);
    for (auto item = registered; *item; ++item)
        require(actions.count(*item) + typed.count(*item) + local.count(*item) == 1,
                std::string("Unmapped or ambiguous window action ") + *item);
    auto exchange = App::fs::path(g_get_user_config_dir()) / "Models & Parts.3d";
    App::fs::create_directories(exchange);
    App::Automation::Connection connection("");
    auto                        act = [&](const char* action) {
        g_action_group_activate_action(G_ACTION_GROUP(w.window()), action, nullptr);
        pump(420);
    };
    auto             visible = [&]() { return adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(w.window())); };
    std::string      workspace;
    std::atomic_bool stop{false};
    auto             invoke = [&](std::string name, Json args = Json::object()) {
        if (name != "instances_list" && name != "instance_attach")
            args["workspace_id"] = workspace;
        return std::async(std::launch::async, [&, name, args] {
            return Json::parse(
                connection.invoke(Json{{"version", App::Automation::bridge_version}, {"name", name}, {"arguments", args}}.dump(), stop));
        });
    };
    auto collect = [&](std::future<Json> pending, bool fail = false) {
        for (int i = 0; i < 1000 && pending.wait_for(0ms) != std::future_status::ready; ++i)
            pump(10);
        if (pending.wait_for(0ms) != std::future_status::ready)
            stop = true;
        auto reply = pending.get();
        require(reply.contains("error") == fail, reply.dump().substr(0, 512));
        return reply;
    };
    auto call     = [&](std::string name, Json args = Json::object(), bool fail = false) { return collect(invoke(name, args), fail); };
    auto revision = [](const Json& p) { return Json{{"document_id", p.at("document_id")}, {"expected_generation", p.at("generation")}}; };
    auto button   = icon_button(w.widget("header"), "insert-link-symbolic");
    if (button && !gtk_widget_get_mapped(button))
        button = icon_button(w.widget("bottom"), "insert-link-symbolic");
    require(GTK_IS_TOGGLE_BUTTON(button) && !g_strcmp0(gtk_actionable_get_action_name(GTK_ACTIONABLE(button)), "win.share-agent"),
            "Missing agent sharing toggle");
    auto sharing = [&](bool on) {
        g_autoptr(GVariant) value = g_action_group_get_action_state(group, "share-agent");
        require(value && g_variant_get_boolean(value) == on && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(button)) == on &&
                    !g_strcmp0(gtk_widget_get_tooltip_text(button), on ? "Stop Sharing with Agents" : "Share with an Agent"),
                "Sharing controls disagree");
    };
    auto toggle = [&] {
        graphene_rect_t bounds;
        auto            root = GTK_WIDGET(w.window());
        require(gtk_widget_get_mapped(button) && gtk_widget_compute_bounds(button, root, &bounds), "Sharing toggle hidden");
        auto hit = gtk_widget_pick(root, bounds.origin.x + bounds.size.width / 2, bounds.origin.y + bounds.size.height / 2,
                                   GTK_PICK_DEFAULT);
        require(hit && gtk_widget_get_ancestor(hit, GTK_TYPE_BUTTON) == button && gtk_widget_activate(button), "Sharing toggle blocked");
        pump(480);
    };
    auto shared_id = [&] {
        sharing(true);
        require(ADW_IS_ALERT_DIALOG(visible()), "Missing sharing ID");
        auto body = std::string(adw_alert_dialog_get_body(ADW_ALERT_DIALOG(visible())));
        adw_dialog_close(visible());
        pump(500);
        return body.substr(body.find_last_of('\n') + 1);
    };
    sharing(false);
    capture(w, "agent-off");
    toggle();
    auto first = shared_id();
    capture(w, "agent-on");
    act("share-agent");
    sharing(false);
    act("share-agent");
    auto id        = shared_id();
    auto instances = call("instances_list").at("instances");
    require(std::find(instances.begin(), instances.end(), id) != instances.end() &&
                std::find(instances.begin(), instances.end(), first) == instances.end(),
            "Stale or missing shared window");
    // A failed dialog assertion must cancel the worker before its future joins.
    struct CancelPending
    {
        std::future<Json>& pending;
        std::atomic_bool&  stop;
        ~CancelPending()
        {
            if (pending.valid())
                stop = true;
        }
    };
#ifdef __APPLE__
    auto picker          = mac_folder_picker;
    auto in_exchange     = [&] { return mac_in_folder(exchange.c_str()); };
    auto select_exchange = [&] { mac_set_folder(exchange.c_str()); };
    auto finish_picker   = mac_finish_picker;
#else
    // GTK implements the in-process GtkFileDialog with a GtkFileChooser.
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    auto chooser            = [] { return window_named("Choose Exchange Folder"); };
    auto picker             = [&] { return chooser() && gtk_widget_get_mapped(GTK_WIDGET(chooser())); };
    g_autoptr(GFile) folder = g_file_new_for_path(exchange.c_str());
    auto in_exchange        = [&] {
        g_autoptr(GFile) current = gtk_file_chooser_get_current_folder(GTK_FILE_CHOOSER(chooser()));
        return current && g_file_equal(current, folder);
    };
    auto select_exchange = [&] {
        auto dialog = GTK_FILE_CHOOSER(chooser());
        require(gtk_file_chooser_get_action(dialog) == GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER &&
                    gtk_file_chooser_set_current_folder(dialog, folder, nullptr),
                "Expected a folder picker");
    };
    auto finish_picker = [&](bool accept) {
        if (accept)
            gtk_widget_activate_default(GTK_WIDGET(chooser()));
        else
            gtk_window_close(chooser());
    };
    G_GNUC_END_IGNORE_DEPRECATIONS
#endif
    auto browse = [&](GtkWidget* directory) {
        require(directory && gtk_widget_grab_focus(directory) && gtk_widget_activate(directory), "Cannot browse for an exchange folder");
        require(wait_until(picker), "Missing folder chooser");
    };
    auto choose_folder = [&](GtkWidget* directory) {
        browse(directory);
        select_exchange();
        require(wait_until(in_exchange), "Could not navigate to the exchange folder");
        finish_picker(true);
        require(wait_until([&] { return !picker() && has_text(directory, exchange.string()); }), "Folder selection was not applied");
    };
    enum Grant { Edit, Files, Printer, StartAce, StartExternal };
    auto pair = [&](std::set<Grant> grants) {
        bool          edit_grant    = grants.count(Edit);
        bool          file_grant    = grants.count(Files);
        bool          printer_grant = grants.count(Printer);
        bool          external      = grants.count(StartExternal);
        bool          allow_start   = external || grants.count(StartAce);
        auto          pending       = invoke("instance_attach", {{"instance_id", id}});
        CancelPending cancel{pending, stop};
        pump(650);
        auto dialog = visible();
        require(dialog, "Missing pairing request");
        auto edits   = row(GTK_WIDGET(dialog), "Edit and slice projects");
        auto printer = row(GTK_WIDGET(dialog), "Request LAN checks and printer dialogs");
        auto direct  = row(GTK_WIDGET(dialog), "Allow unattended printing");
        auto source  = row(GTK_WIDGET(dialog), "Filament source");
        require(edits && printer && direct && source && !adw_switch_row_get_active(ADW_SWITCH_ROW(edits)) &&
                    !adw_switch_row_get_active(ADW_SWITCH_ROW(printer)) && !adw_switch_row_get_active(ADW_SWITCH_ROW(direct)) &&
                    !gtk_widget_get_visible(direct) && !gtk_widget_get_visible(source),
                "Unsafe grants");
        adw_switch_row_set_active(ADW_SWITCH_ROW(edits), edit_grant);
        adw_switch_row_set_active(ADW_SWITCH_ROW(printer), printer_grant);
        require(gtk_widget_get_visible(direct) == printer_grant, "Missing permission dependency");
        auto hint = std::string(adw_action_row_get_subtitle(ADW_ACTION_ROW(direct)));
        if (!lan.checks)
            require(!gtk_widget_is_sensitive(direct) && hint.find("LAN Printers") != std::string::npos,
                    "Missing local printer selection hint");
        if (allow_start) {
            require(gtk_widget_is_sensitive(direct) && hint.find(w.project().machine) != std::string::npos &&
                        hint.find(w.project().filament.substr(0, w.project().filament.find(" @"))) != std::string::npos,
                    "Unattended print permission missing the selected profiles");
            adw_switch_row_set_active(ADW_SWITCH_ROW(direct), true);
            adw_switch_row_set_active(ADW_SWITCH_ROW(printer), false);
            require(!adw_switch_row_get_active(ADW_SWITCH_ROW(direct)), "Removing printer access retained unattended permission");
            adw_switch_row_set_active(ADW_SWITCH_ROW(printer), true);
            adw_switch_row_set_active(ADW_SWITCH_ROW(direct), true);
            require(gtk_widget_get_visible(source), "No filament selection");
            adw_combo_row_set_selected(ADW_COMBO_ROW(source), external ? 1 : 0);
            if (!external)
                capture(w, "agent-unattended");
        }
        auto directory = row(GTK_WIDGET(dialog), "Exchange directory (optional)");
        require(ADW_IS_ACTION_ROW(directory) && has_text(directory, "Choose a folder…"), "New connection inherited a directory");
        if (file_grant) {
            if (printer_grant && !lan.checks)
                capture(w, "agent-permissions");
            choose_folder(directory);
            if (!printer_grant) {
                browse(directory);
                require(wait_until(in_exchange), "Folder chooser did not reopen in the exchange folder");
                finish_picker(false);
                require(wait_until([&] { return !picker(); }) && has_text(directory, exchange.string()),
                        "Cancelling changed the directory");
                capture(w, "agent-exchange");
            }
        }
        gtk_widget_activate(adw_dialog_get_default_widget(dialog));
        auto permissions = collect(std::move(pending));
        auto next        = permissions.at("workspace_id").get<std::string>();
        require(!next.empty() && next != workspace, "Reused a workspace ID");
        workspace = next;
        require(permissions.at("live") && permissions.at("write") == edit_grant && permissions.at("files") == file_grant &&
                    permissions.at("printer_review") == printer_grant && permissions.at("unattended_print") == allow_start,
                "Unexpected grants");
        pump(550);
        require(call("capabilities", {{"op", "shape"}}).at("unattended_print") == allow_start,
                "Operation schema lost the start permission");
        if (printer_grant) {
            auto printing = call("capabilities").at("printing");
            require(printing.at("requires_approval") == !allow_start &&
                        printing.at("unattended_source") == (allow_start ? (external ? "external" : "ace") : "none"),
                    "Wrong unattended printing capabilities");
        }
    };
    auto request = [&](const char* action, bool fail = false) { return call("printer_request", {{"action", action}}, fail); };
    auto dismiss = [&] {
        require(visible(), "No dialog to dismiss");
        adw_dialog_close(visible());
        pump(550);
    };
    auto close_printer_menu = [&] {
        require(!visible() && gtk_widget_get_mapped(w.widget("printer-selector")), "Expected the printer menu");
        gtk_menu_button_popdown(GTK_MENU_BUTTON(w.get("printer-button")));
        pump(370);
    };
    auto redacted = [&](const Json& data) {
        for (auto hidden : {"192.168.", "fingerprint", "mock-device", "mock-task", "camera", "light", "address", "Plate123.gcode"})
            require(data.dump().find(hidden) == std::string::npos, "Leaked printer details");
    };
    Json print;
    auto selected = [&](std::string action, bool fail = false) {
        return call("printer_request", {{"action", action}, {"printer_id", print.at("printer_id")}}, fail);
    };
    auto status = [&] {
        auto data = selected("status");
        redacted(data);
        return Json(data.at("printers").front());
    };
    auto refresh = [&] {
        auto data = selected("refresh");
        require(data.at("printers").front().at("printer_id") == print.at("printer_id"), "Printer identity changed");
    };
    auto inspect = [&] { print["slice_id"] = call("project_inspect").at("plates").front().at("slice_id"); };
    Json review;
    auto state       = [&] { return call("review_status", {{"review_id", review.at("review_id")}}).at("state").get<std::string>(); };
    auto open_review = [&] {
        review = call("print_request_review", print);
        pump(510);
        require(visible() && state() == "pending" && !lan.sent && !lan.watching, "Review bypassed authorization");
        auto start = button_named(GTK_WIDGET(visible()), "Start Print");
        require(start && !gtk_widget_is_sensitive(start), "Start enabled before readiness");
    };
    if (g_getenv("SLICER_TEST_UNATTENDED")) {
        // Only the user's local selection pins a printer for unattended use.
        act("sample");
        act("slice");
        wait(w);
        require(w.preview(), "Missing project slice");
        auto detach = [&] {
            call("workspace_close");
            pump(420);
        };
        act("printer-status");
        wait(w);
        close_printer_menu();
        gtk_menu_button_popup(GTK_MENU_BUTTON(w.get("printer-actions")));
        g_signal_emit_by_name(w.widget("printer-disconnect"), "clicked");
        pump(400);
        require(!lan.watching, "Explicit disconnect left the watch open");
        auto connect_printer = [&] {
            print = revision(call("project_inspect"));
            inspect();
            print["printer_id"] = request("last").at("printers").front().at("printer_id");
            return status();
        };
        pair({Printer, StartAce});
        lan.change_device();
        require(!connect_printer().at("can_start_unattended"), "Replaced printer inherited permission");
        call("print_start_unattended", print, true);
        require(!lan.print_attempts && !visible(), "Wrong printer received a print");
        detach();
        act("printer-status");
        wait(w);
        require(ADW_IS_ALERT_DIALOG(visible()) && !lan.watching, "Automatic reconnect accepted a replacement");
        dismiss();
        gtk_menu_button_popup(GTK_MENU_BUTTON(w.get("printer-button")));
        pump(350);
        auto replacement = row(w.widget("printer-selector"), "Studio");
        require(replacement && gtk_widget_is_sensitive(replacement), "Cannot explicitly select the replacement");
        require(gtk_widget_activate(replacement), "Could not activate replacement row");
        wait(w);
        require(lan.watching, "Replacement selection failed");
        pair({Printer, StartAce});
        auto attempts              = lan.print_attempts;
        auto spools                = lan.sample();
        spools.slots.front().color = "#112233";
        lan.publish(spools);
        require(!connect_printer().at("can_start_unattended"), "Mismatched ACE spool accepted");
        call("print_start_unattended", print, true);
        require(lan.watching && lan.print_attempts == attempts && !visible(), "Failed preflight disturbed the printer");
        detach();
        pair({Printer});
        require(!connect_printer().at("can_start_unattended"), "New connection inherited a start grant");
        call("print_start_unattended", print, true);
        detach();

        // The local user can explicitly authorize a single external spool. An
        // uncertain transfer consumes that grant, even after a fresh check.
        pair({Printer, StartExternal});
#ifdef KLEIN_OPTIONAL_SLICE_REPORT
        if (!w.preview()->warning.empty()) {
            capture(w, "missing-report");
            require(!connect_printer().at("can_start_unattended"), "Slice warning allowed an unattended start");
            call("print_start_unattended", print, true);
            require(lan.print_attempts == attempts && !visible(), "Unreviewed slice reached the printer");
            detach();
            return;
        }
#endif
        require(connect_printer().at("can_start_unattended"), "Approved external spool unavailable");
        auto stale                   = print;
        stale["expected_generation"] = 0;
        call("print_start_unattended", stale, true);
        stale             = print;
        stale["slice_id"] = "old";
        call("print_start_unattended", stale, true);
        require(lan.print_attempts == attempts && !visible(), "Stale request printed");
        lan.expect_external = true;
        lan.print_error     = App::Lan::Error::Uncertain;
        review              = call("print_start_unattended", print);
        require(state() == "unconfirmed" && lan.print_attempts == attempts + 1 && ADW_IS_ALERT_DIALOG(visible()), "Lost uncertain start");
        dismiss();
        pump(550);
        refresh();
        require(!status().at("can_start_unattended") && !call("capabilities").at("unattended_print"), "Rearmed an uncertain start");
        call("print_start_unattended", print, true);
        require(lan.print_attempts == attempts + 1, "Repeated an uncertain start");
        detach();
        lan.expect_external = false;
        lan.print_error.reset();
        lan.load_color(App::Lan::slice_paints(w.preview()->gcode).front().color);
        pair({Edit, Printer, StartAce});
        require(connect_printer().at("can_start_unattended"), "Matching ACE spool unavailable");
        open_review();
        dismiss();
        pump(550);
        refresh();
        require(status().at("can_start_unattended"), "Dismissed review used the start grant");
        lan.defer_command = true;
        review            = call("print_start_unattended", print);
        require(!visible() && state() == "transferring" && lan.sent.get() == &w.preview()->gcode && lan.print_attempts == attempts + 2,
                "Unattended print did not transfer the current preview once");
        call("print_start_unattended", print, true);
        lan.finish_command();
        wait(w);
        require(state() == "accepted" && !call("capabilities").at("unattended_print") && lan.print_attempts == attempts + 2,
                "Unattended start was repeated or lost");
        require(!visible() && gtk_widget_get_mapped(w.widget("monitor")), "Unattended start interrupted the workspace");

        toggle();
        sharing(false);
        call("project_inspect", Json::object(), true);
        call("workspace_close", Json::object(), true);
        instances = call("instances_list").at("instances");
        require(std::find(instances.begin(), instances.end(), id) == instances.end(), "Shared window still advertised");
        return;
    }
    // Cancelling before a grant must release both the dialog and window.
    auto          abandoned = invoke("instance_attach", {{"instance_id", id}});
    CancelPending cancel{abandoned, stop};
    pump(650);
    require(visible(), "Missing initial approval");
    browse(row(GTK_WIDGET(visible()), "Exchange directory (optional)"));
    stop = true;
    collect(std::move(abandoned), true);
    stop = false;
    require(wait_until([&] { return !visible() && !picker(); }), "Cancelled attachment left a dialog open");
    std::ofstream(exchange / "segment.gcode") << "M83\nG1 X1 Y1 Z0.2\nG1 X2 F1200 E1\n";
    pair({Files});
    require(call("viewer_open", {{"path", "segment.gcode"}}).at("layers") == 1, "Read-only file access failed");
    auto p              = call("project_inspect");
    auto input          = revision(p);
    input["operations"] = Json::parse(R"([{"op":"shape","kind":"key_tag"}])");
    call("edit_preview", input, true);
    call("printer_request", {{"action", "discover"}}, true);
    call("printer_request", {{"action", "last"}}, true);
    require(!call("capabilities").at("printing").at("granted") && lan.checks == 0, "Printer access without a grant");
    call("workspace_close");
    pump(400);
    pair({Edit});
    auto denied = call("viewer_open", {{"path", "segment.gcode"}}, true);
    require(denied.at("error").get<std::string>().find("File access disabled") != std::string::npos, "Expected a file permission error");
    call("printer_request", {{"action", "last"}}, true);
    call("desktop_request", {{"action", "printer-status"}}, true);
    require(!lan.checks, "Edit grant allowed a printer connection");
    call("workspace_close");
    pump(400);
    pair({Edit, Printer, Files});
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
    call("desktop_request", {{"action", "printer-status"}}, true);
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
    require(call("capabilities").at("printing").at("can_use_last"), "Missing saved printer");
    request("check", true);
    request("status", true);
    request("camera", true);
    request("light", true);
    require(lan.checks == 0 && !lan.streaming && lan.changes.empty(), "Unexpected printer access");

    // Cancellation while no socket read is pending must reach the outstanding
    // search. Disconnecting from the next session must not cancel a GTK search.
    lan.check_delay_ms = 5000;
    auto pending       = invoke("printer_request", {{"action", "discover"}});
    for (int i = 0; i < 100 && !w.working(); ++i)
        pump(10);
    require(w.working(), "Agent search did not start");
    stop = true;
    collect(std::move(pending), true);
    stop = false;
    pump(470);
    require(!w.working() && lan.cancellations == 1, "Disconnected search was not cancelled");
    pair({Edit, Printer});
    act("printer-status");
    require(w.working(), "Expected an in-progress GTK search");
    call("workspace_close");
    pump(300);
    require(w.working() && lan.cancellations == 1, "Agent cancelled the user's search");
    act("cancel");
    require(!w.working() && lan.cancellations == 2, "User search cancellation failed");
    lan.check_delay_ms = 100;
    pair({Printer});
    call("desktop_view", view, true);

    auto reports = request("discover");
    redacted(reports);
    print               = revision(p);
    print["printer_id"] = reports.at("printers").front().at("printer_id");
    require(reports.at("printers").size() == 2 && reports.at("printers").back().at("status") == "cloud", "Missing cloud state");
    print["slice_id"] = "old";
    call("print_request_review", print, true);
    require(status().at("live") && lan.watching, "Status did not select the printer");
    require(request("last").at("printers").front().at("printer_id") == print.at("printer_id"), "Lost active identity");
    auto checks = lan.checks;
    require(status().at("can_start_review") && lan.checks == checks, "Polling reconnected the printer");
    inspect();
    require(!status().at("can_start_unattended") && call("capabilities").at("printing").at("requires_approval"), "Unsafe printer default");
    call("print_start_unattended", print, true);
    require(!visible() && !lan.print_attempts && lan.watching, "Review grant authorized direct printing");
    auto approve = [&](bool wait_for_print = true) {
        auto dialog = GTK_WIDGET(visible());
        auto ready  = row(dialog, "Bed clear, nozzle and spools checked");
        adw_switch_row_set_active(ADW_SWITCH_ROW(ready), true);
        adw_combo_row_set_selected(ADW_COMBO_ROW(descendant(dialog, ADW_TYPE_COMBO_ROW)), 1);
        auto start = button_named(dialog, "Start Print");
        require(gtk_widget_is_sensitive(start) && gtk_widget_activate(start), "Simulator readiness failed");
        pump(500);
        if (wait_for_print)
            wait(w);
    };
    open_review();
    request("discover", true);
    require(!status().at("live") && lan.checks == checks, "Query interrupted print review");
    dismiss();
    require(state() == "dismissed" && !lan.sent && !lan.selected, "Dismissal sent a print or leaked the session");
    call("print_request_review", print, true);
    refresh();
    open_review();
    call("workspace_close");
    pump(400);
    approve();
    require(!lan.sent && !visible() && lan.print_attempts == 0, "Revoked review sent a print");
    capture(w, "agent-review-expired");
    pair({Edit, Printer, Files});
    inspect();
    print["printer_id"] = request("last").at("printers").front().at("printer_id");
    for (auto [error, expected] :
         std::initializer_list<std::pair<App::Lan::Error, std::string>>{{App::Lan::Error::Changed, "invalidated"},
                                                                        {App::Lan::Error::Refused, "refused"},
                                                                        {App::Lan::Error::Cancelled, "cancelled"},
                                                                        {App::Lan::Error::Uncertain, "unconfirmed"}}) {
        lan.print_error = error;
        auto attempts   = lan.print_attempts;
        open_review();
        approve();
        require(state() == expected && ADW_IS_ALERT_DIALOG(visible()), "Incorrect transfer outcome");
        dismiss();
        require(!lan.sent && lan.print_attempts == attempts + 1, "Unexpected automatic retry");
        // Each additional approval below is a separate, simulated user decision.
        refresh();
    }
    lan.print_error.reset();
    open_review();
    auto reviewed     = w.preview();
    lan.defer_command = true;
    approve(false);
    require(w.working() && state() == "transferring" && !status().at("live"), "Lost a pending transfer");
    request("discover", true);
    selected("refresh", true);
    lan.finish_command();
    wait(w);
    require(state() == "accepted" && lan.sent && lan.sent.get() == &reviewed->gcode && *lan.sent == w.preview()->gcode,
            "Simulator did not receive the exact reviewed preview");
    auto live = status();
    require(live.at("status") == "printing" && live.at("metrics").at("layer") == 70 && live.at("can_pause") && !live.at("can_resume") &&
                live.at("age_ms") >= 0,
            "Wrong live status");
    auto control = [&](const char* action, bool fail = false) {
        return call("printer_request", {{"action", action}, {"printer_id", print.at("printer_id")}, {"job_id", live.at("job_id")}}, fail);
    };
    selected("pause", true);
    control("resume", true);
    // A task can disappear and return with the same identity between reads.
    lan.change_task();
    lan.change_task();
    control("pause", true);
    require(status().at("job_id") != live.at("job_id"), "Reused a stale job handle");
    live = status();
    control("pause");
    pump(550);
    require(ADW_IS_ALERT_DIALOG(visible()) && lan.controls.empty(), "Pause bypassed confirmation");
    dismiss();
    require(lan.controls.empty(), "Dismissal sent printer control");
    control("pause");
    pump(550);
    lan.change_task();
    lan.change_task();
    adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(visible()), "apply");
    dismiss();
    require(lan.controls.empty() && ADW_IS_ALERT_DIALOG(visible()), "Applied a control to a replacement job");
    dismiss();
    auto confirm_control = [&](const char* action) {
        auto count = lan.controls.size();
        control(action);
        pump(550);
        require(ADW_IS_ALERT_DIALOG(visible()) && lan.controls.size() == count, "Bypassed control confirmation");
        auto dialog = ADW_ALERT_DIALOG(visible());
        require(!g_strcmp0(adw_alert_dialog_get_default_response(dialog), "cancel"), "Unsafe control default");
        adw_alert_dialog_set_close_response(dialog, "apply");
        dismiss();
    };
    live = status();
    confirm_control("pause");
    require(lan.controls == std::vector<App::Lan::Action>{App::Lan::Action::Pause} && status().at("can_resume"), "Missing confirmed pause");
    // The local job indicator keeps the watch even without a dialog or viewer.
    checks = lan.checks;
    require(!visible() && gtk_widget_get_mapped(w.widget("monitor-pause")) && lan.watching &&
                !call("capabilities").at("printing").at("can_query"),
            "The local job lost ownership of its session");
    selected("refresh", true);
    request("discover", true);
    require(status().at("status") == "paused" && lan.checks == checks, "Agent replaced the local job");
    selected("monitor");
    pump(440);
    // Open video from GTK only. Agent reads must preserve both native views.
    require(lan.streams == 0 && lan.changes.empty(), "Agent touched printer peripherals");
    close_printer_menu();
    bool playback = Gnome::PrinterMonitor::video_available();
    auto camera   = w.widget("monitor-camera");
    require(gtk_widget_get_mapped(camera) && gtk_widget_is_sensitive(camera) == playback, "Wrong camera availability");
    if (playback) {
        require(gtk_widget_activate(camera), "The local print toolbar has no camera shortcut");
        pump(510);
    }
    auto viewer = camera_window();
    require(bool(viewer) == playback && lan.streaming == playback, "Wrong local viewer state");
    checks = lan.checks;
    selected("monitor");
    pump(350);
    require(gtk_widget_get_mapped(w.widget("printer-selector")), "Monitor did not open the printer menu");
    selected("colors");
    pump(480);
    require(visible() && button_named(GTK_WIDGET(visible()), "Apply Colors") && !gtk_widget_get_visible(w.widget("printer-selector")),
            "Spool mapping did not replace the printer menu");
    dismiss();
    selected("refresh", true);
    request("discover", true);
    selected("camera", true);
    selected("light", true);
    require(status().at("status") == "paused" && lan.checks == checks && lan.streaming == playback && lan.streams == (playback ? 1 : 0) &&
                lan.changes.empty(),
            "Agent disturbed local playback");
    view["mode"] = "prepare";
    view.erase("layer");
    view.erase("end_layer");
    call("desktop_view", view);
    require(lan.streaming == playback && lan.watching, "Prepare interrupted the user's stream");
    selected("monitor");
    pump(440);
    if (viewer)
        gtk_window_close(viewer);
    pump(480);
    require(!lan.streaming && lan.watching && lan.checks == checks, "Monitor reopened a connection");
    lan.disconnect();
    selected("status", true);
    control("resume", true);
    close_printer_menu();
    refresh();
    auto reconnected = status();
    require(reconnected.at("job_id") != live.at("job_id"), "Job handle survived reconnection");
    control("resume", true);
    live = reconnected;
    confirm_control("resume");
    require(status().at("can_stop") && status().at("status") == "printing", "Missing confirmed resume");
    confirm_control("stop");
    auto idle = status();
    using App::Lan::Action;
    require(idle.at("status") == "idle" && !idle.contains("job_id") && !idle.at("can_stop") &&
                lan.controls == std::vector<Action>{Action::Pause, Action::Resume, Action::Stop},
            "Unexpected or repeated control");
    control("stop", true);
    require(!visible() && lan.watching && !call("capabilities").at("printing").at("can_query"), "Idle toolbar lost its watch");
    gtk_menu_button_popup(GTK_MENU_BUTTON(w.get("printer-actions")));
    g_signal_emit_by_name(w.widget("printer-disconnect"), "clicked");
    pump(400);
    lan.change_device();
    selected("refresh", true);
    selected("status", true);

    // A copy must remain unsaved without an artificial undo step back to a
    // "saved" revision of the same content.
    auto clean = call("history_move",
                      {{"direction", "undo"}, {"document_id", p.at("document_id")}, {"expected_generation", p.at("generation")}});
    require(!clean.at("dirty"), "Expected the original empty document");
    auto open     = revision(clean);
    open["path"]  = "copy.3mf";
    auto copy     = call("project_open", open);
    auto imported = call("project_inspect");
    require(copy.at("copy") && imported.at("document_id") != clean.at("document_id") &&
                imported.at("generation") == clean.at("generation").get<size_t>() + 1 && imported.at("dirty") && !imported.at("can_undo") &&
                !imported.at("can_redo"),
            "Incorrect history for a desktop copy");
    call("project_new", revision(imported), true);
    act("share-agent");
    sharing(false);
    call("project_inspect", Json::object(), true);
    call("workspace_close", Json::object(), true);
}
