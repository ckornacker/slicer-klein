#include "gnome/Window.hpp"
#include <iostream>
#include <fstream>
#include <stdexcept>

using namespace Slic3r;
using Gnome::Window;

namespace {
void require(bool ok, const std::string& message)
{
    if (!ok)
        throw std::runtime_error(message);
}

void pump(int ms)
{
    auto end = g_get_monotonic_time() + ms * 1000;
    do {
        g_main_context_iteration(nullptr, false);
        g_usleep(1000);
    } while (g_get_monotonic_time() < end);
}

void wait(Window& w)
{
    for (int i = 0; i < 1200 && w.working(); ++i)
        pump(40);
    require(!w.working(), "Job timed out");
    pump(350);
}

void capture(Window& w, const std::string& name, int settle_ms = 400)
{
    pump(settle_ms);
    auto area  = GTK_GL_AREA(w.get("canvas"));
    auto error = gtk_gl_area_get_error(area);
    require(!error, error ? error->message : "OpenGL failed");
    auto dir = g_getenv("SLICER_SCREENSHOTS");
    if (!dir)
        return;
    auto widget                       = GTK_WIDGET(w.window());
    g_autoptr(GdkPaintable) paintable = gtk_widget_paintable_new(widget);
    // A dialog transition can temporarily unmap the window's previous render node.
    g_autoptr(GskRenderNode) node = nullptr;
    for (int attempt = 0; !node && attempt < 30; ++attempt) {
        auto snapshot = gtk_snapshot_new();
        gdk_paintable_snapshot(paintable, snapshot, gtk_widget_get_width(widget), gtk_widget_get_height(widget));
        node = gtk_snapshot_free_to_node(snapshot);
        if (!node) {
            gtk_widget_queue_draw(widget);
            pump(100);
        }
    }
    require(node, "Missing render node for " + name);
    auto renderer                 = gtk_native_get_renderer(GTK_NATIVE(widget));
    g_autoptr(GdkTexture) texture = gsk_renderer_render_texture(renderer, node, nullptr);
    auto path                     = App::fs::path(dir) / (name + ".png");
    require(gdk_texture_save_to_png(texture, path.c_str()), "Cannot write screenshot");
    std::cout << path << std::endl;
}

GtkWidget* row(GtkWidget* root, const char* label)
{
    if (ADW_IS_PREFERENCES_ROW(root) && g_strcmp0(adw_preferences_row_get_title(ADW_PREFERENCES_ROW(root)), label) == 0)
        return root;
    for (GtkWidget* child = gtk_widget_get_first_child(root); child; child = gtk_widget_get_next_sibling(child))
        if (auto match = row(child, label))
            return match;
    return nullptr;
}

GtkWidget* descendant(GtkWidget* root, GType type)
{
    if (G_TYPE_CHECK_INSTANCE_TYPE(root, type))
        return root;
    for (GtkWidget* child = gtk_widget_get_first_child(root); child; child = gtk_widget_get_next_sibling(child))
        if (auto match = descendant(child, type))
            return match;
    return nullptr;
}

std::string content_of(GtkWidget* row) { return gtk_editable_get_text(GTK_EDITABLE(row)); }
GtkWidget*  button_named(GtkWidget* root, const char* label)
{
    if (GTK_IS_BUTTON(root) && g_strcmp0(gtk_button_get_label(GTK_BUTTON(root)), label) == 0)
        return root;
    for (GtkWidget* child = gtk_widget_get_first_child(root); child; child = gtk_widget_get_next_sibling(child))
        if (auto match = button_named(child, label))
            return match;
    return nullptr;
}

GtkWidget* icon_button(GtkWidget* root, const char* icon)
{
    if (GTK_IS_BUTTON(root) && g_strcmp0(gtk_button_get_icon_name(GTK_BUTTON(root)), icon) == 0)
        return root;
    for (GtkWidget* child = gtk_widget_get_first_child(root); child; child = gtk_widget_get_next_sibling(child))
        if (auto match = icon_button(child, icon))
            return match;
    return nullptr;
}

void exercise(Window& w)
{
    auto map = G_ACTION_GROUP(w.window());
    auto act = [&](const char* name) {
        require(g_action_group_get_action_enabled(map, name), std::string("Disabled: ") + name);
        g_action_group_activate_action(map, name, nullptr);
        pump(80);
    };
    auto activate_at = [&](GtkWidget* control, double fraction, const char* message) {
        // Hit-test the window so that an overlay blocking the button also fails the test.
        auto            root = GTK_WIDGET(w.window());
        graphene_rect_t bounds;
        require(control && gtk_widget_compute_bounds(control, root, &bounds), message);
        auto hit    = gtk_widget_pick(root, bounds.origin.x + bounds.size.width * fraction, bounds.origin.y + bounds.size.height * 0.5,
                                      GTK_PICK_DEFAULT);
        auto button = hit ? gtk_widget_get_ancestor(hit, GTK_TYPE_BUTTON) : nullptr;
        require(button && (button == control || gtk_widget_is_ancestor(button, control)) && gtk_widget_activate(button), message);
        pump(350);
    };
    auto mode             = ADW_TOGGLE_GROUP(w.get("mode"));
    auto preview          = ADW_TOGGLE(w.get("preview-toggle"));
    auto activate_preview = [&] {
        require(adw_toggle_get_enabled(preview), "Preview disabled on a printable plate");
        activate_at(GTK_WIDGET(mode), 0.75, "Preview is not clickable");
    };
    auto rotate = [&] {
        auto button = gtk_widget_get_first_child(w.widget("tools"));
        while (button && g_strcmp0(gtk_actionable_get_action_name(GTK_ACTIONABLE(button)), "win.rotate"))
            button = gtk_widget_get_next_sibling(button);
        require(button && g_strcmp0(gtk_button_get_icon_name(GTK_BUTTON(button)), "object-rotate-left-symbolic") == 0,
                "Rotate arrow must point counterclockwise");
        activate_at(button, 0.5, "Rotate is not clickable");
    };
    auto split   = ADW_OVERLAY_SPLIT_VIEW(w.get("split"));
    auto sidebar = [&](bool show) {
        if (!adw_overlay_split_view_get_collapsed(split))
            return;
        if (adw_overlay_split_view_get_show_sidebar(split) != show) {
            act("sidebar");
            pump(480);
        }
    };
    auto theme = gtk_icon_theme_get_for_display(gtk_widget_get_display(GTK_WIDGET(w.window())));
    for (auto icon : {"package-x-generic-symbolic", "sidebar-show-symbolic", "edit-undo-symbolic", "edit-redo-symbolic",
                      "object-rotate-left-symbolic", "zoom-fit-best-symbolic", "view-restore-symbolic", "view-app-grid-symbolic"})
        require(gtk_icon_theme_has_icon(theme, icon), std::string("Icon unavailable: ") + icon);
    capture(w, "empty");
    sidebar(true);
    require(!GTK_IS_EDITABLE(w.widget("primary")) && !GTK_IS_EDITABLE(w.widget("plates")), "Editable action control");
    require(gtk_widget_child_focus(w.widget("setup"), GTK_DIR_TAB_FORWARD), "Cannot navigate setup with Tab");
    require(!g_action_group_get_action_enabled(map, "slice"), "Empty plate enabled slicing");
    require(!adw_toggle_get_enabled(preview), "Empty plate enabled Preview");
    require(!g_action_group_get_action_enabled(map, "print"), "Empty plate enabled LAN print");
    for (auto key : {"Printer model", "Nozzle", "Filament", "Print profile"}) {
        auto choice = row(w.widget("setup"), key);
        require(choice && ADW_IS_COMBO_ROW(choice) && !GTK_IS_EDITABLE(choice), key);
        require(gtk_accessible_get_accessible_role(GTK_ACCESSIBLE(choice)) == GTK_ACCESSIBLE_ROLE_COMBO_BOX, "Invalid dropdown role");
        require(gtk_widget_grab_focus(choice), "Inaccessible selection");
    }
    auto nozzle = ADW_COMBO_ROW(row(w.widget("setup"), "Nozzle"));
    gtk_widget_grab_focus(GTK_WIDGET(nozzle));
    adw_action_row_activate(ADW_ACTION_ROW(nozzle));
    pump(350);
    auto popup = descendant(GTK_WIDGET(nozzle), GTK_TYPE_POPOVER);
    require(popup && gtk_widget_get_visible(popup), "Nozzle popup did not open");
    gtk_popover_popdown(GTK_POPOVER(popup));
    pump(300);
    require(!gtk_widget_get_visible(popup), "Nozzle popup did not close");
    adw_combo_row_set_selected(nozzle, 3);
    require(w.project().machine == "Anycubic Kobra 4 0.8 nozzle", "Nozzle not applied");
    act("undo");
    require(w.project().machine == "Anycubic Kobra 4 0.4 nozzle", "Nozzle undo failed");
    sidebar(false);
    activate_at(w.widget("sample"), .5, "Try a Key Tag is not clickable");
    require(w.project().plate().parts.size() == 1 && w.project().plate().parts.front().bounds().sizes().isApprox(App::Vec(60, 18, 3)),
            "The starter should be a 60 × 18 × 3 mm key tag");
    auto check_angle = [&](int degrees) {
        auto expected = "Z rotation " + std::to_string(degrees) + "°";
        require(gtk_widget_get_mapped(w.widget("rotation")) && gtk_label_get_text(GTK_LABEL(w.get("rotation"))) == expected,
                "Missing rotation feedback for " + expected);
        auto spin = ADW_SPIN_ROW(row(w.widget("models"), "Rotate Z (°)"));
        require(spin && adw_spin_row_get_value(spin) == degrees, "Models panel disagrees with the rotation readout");
    };
    capture(w, "prepare");
    check_angle(0);
    auto     settings = gtk_widget_get_settings(w.widget("canvas"));
    gboolean animations;
    g_object_get(settings, "gtk-enable-animations", &animations, nullptr);
    g_object_set(settings, "gtk-enable-animations", false, nullptr);
    rotate();
    capture(w, "tag-rotated");
    require(w.project().plate().parts.front().rotation.z() == 90, "Rotate did not turn the sample");
    check_angle(90);
    act("undo");
    check_angle(0);
    g_object_set(settings, "gtk-enable-animations", true, nullptr);
    w.open({App::fs::path(TEST_DATA_DIR) / "tablet-stand.obj"});
    wait(w);
    require(w.project().plate().selected == 1, "Stand was not selected");
    auto stand = w.project().plate().parts.back();
    capture(w, "stand-before");
    rotate();
    capture(w, "stand-after");
    const auto& rotated     = w.project().plate().parts.back();
    App::Vec    size_before = stand.bounds().sizes();
    require(rotated.position == stand.position &&
                rotated.bounds().sizes().isApprox(App::Vec(size_before.y(), size_before.x(), size_before.z())),
            "Rotate did not swap the footprint of the selected model in place");
    require(rotated.transform().linear().col(0).isApprox(App::Vec::UnitY()), "Rotate did not turn counterclockwise viewed from above");
    require(w.project().plate().parts.front().rotation.z() == 0, "Rotate changed the other model");
    act("rotate");
    capture(w, "stand-turning", 65);
    check_angle(180);
    act("rotate");
    check_angle(270);
    act("rotate");
    check_angle(0);
    require(w.project().plate().parts.back().transform().isApprox(stand.transform()), "Four turns changed the model");
    for (int angle : {270, 180, 90, 0}) {
        act("undo");
        check_angle(angle);
    }
    require(w.project().plate().parts.back().transform().isApprox(stand.transform()), "Rotate did not undo as one edit");
    act("undo");
    g_object_set(settings, "gtk-enable-animations", animations, nullptr);
    act("fit");
    auto canvas                       = w.widget("canvas");
    g_autoptr(GListModel) controllers = gtk_widget_observe_controllers(canvas);
    for (unsigned i = 0; i < g_list_model_get_n_items(controllers); ++i) {
        g_autoptr(GObject) controller = G_OBJECT(g_list_model_get_item(controllers, i));
        if (GTK_IS_GESTURE_DRAG(controller) && gtk_gesture_single_get_button(GTK_GESTURE_SINGLE(controller)) == 1) {
            g_signal_emit_by_name(controller, "drag-begin", gtk_widget_get_width(canvas) * 0.5, gtk_widget_get_height(canvas) * 0.5);
            g_signal_emit_by_name(controller, "drag-update", 32.0, 12.0);
            pump(200);
            g_signal_emit_by_name(controller, "drag-end", 32.0, 12.0);
            break;
        }
    }
    require(w.project().plate().parts.front().position.x() != 130, "Dragging did not move the model");
    act("undo");
    require(w.project().plate().parts.front().position.x() == 130, "Dragging did not undo as one edit");
    act("duplicate");
    require(w.project().plate().parts.size() == 2, "Missing copy");
    act("undo");
    act("redo");
    act("delete");
    act("add-plate");
    w.open({App::fs::path(TEST_DATA_DIR) / "20mm_cube.obj"});
    wait(w);
    require(w.project().plate().parts.size() == 1, "Import failed");
    adw_toggle_group_set_active(ADW_TOGGLE_GROUP(w.get("panel")), 1);
    sidebar(true);
    auto size = ADW_SPIN_ROW(row(w.widget("models"), "Scale (%)"));
    gtk_widget_grab_focus(GTK_WIDGET(size));
    gtk_editable_set_text(GTK_EDITABLE(size), "200");
    adw_spin_row_update(size);
    require(w.project().plate().parts[0].scale == 2, "Scale failed");
    capture(w, "models");
    adw_toggle_group_set_active(ADW_TOGGLE_GROUP(w.get("panel")), 0);
    auto x = ADW_SPIN_ROW(row(w.widget("models"), "Center X (mm)"));
    adw_spin_row_set_value(x, 0);
    require(!g_action_group_get_action_enabled(map, "slice"), "Out-of-volume model can be sliced");
    require(!adw_toggle_get_enabled(preview), "Out-of-volume model enabled Preview");
    adw_spin_row_set_value(x, 100);
    adw_combo_row_set_selected(nozzle, 3);
    require(w.project().plate().parts.front().position.x() == 100, "Nozzle change moved the model");
    act("undo");
    sidebar(false);
    act("advanced");
    pump(700);
    capture(w, "settings");
    auto dialog = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(w.window()));
    require(dialog, "Settings did not open");
    auto search = gtk_widget_get_ancestor(adw_dialog_get_focus(dialog), GTK_TYPE_SEARCH_ENTRY);
    require(search, "Missing settings search");
    gtk_editable_set_text(GTK_EDITABLE(search), "wall loops");
    pump(750);
    capture(w, "search");
    auto loops = row(GTK_WIDGET(dialog), "Wall loops");
    require(loops && gtk_widget_get_visible(loops), "Search hid wall loops");
    require(!gtk_widget_get_visible(row(GTK_WIDGET(dialog), "Layer height (mm)")), "Search did not hide unrelated rows");
    adw_spin_row_set_value(ADW_SPIN_ROW(loops), 3);
    require(!w.project().overrides.count("wall_loops"), "Draft leaked");
    auto apply = adw_dialog_get_default_widget(dialog);
    require(apply && gtk_widget_activate(apply), "Cannot activate Apply");
    pump(800);
    require(w.project().overrides.at("wall_loops") == "3", "Draft was not applied");
    activate_preview();
    wait(w);
    require(w.preview() && w.preview()->layers.size() == 200, "Wrong cube slice");
    require(gtk_widget_get_visible(w.widget("layer-bar")), "Preview did not show layers");
    require(g_action_group_get_action_enabled(map, "export"), "Fresh export disabled");
    g_autofree char* dir = g_dir_make_tmp("anycubic-export-XXXXXX", nullptr);
    require(dir, "Cannot create export folder");
    auto output = App::fs::path(dir) / "print.gcode";
    w.export_result(output);
    wait(w);
    std::ifstream input(output, std::ios::binary);
    std::string   contents((std::istreambuf_iterator<char>(input)), {});
    require(contents == w.preview()->gcode && contents.find("wall_loops = 3") != std::string::npos, "Wrong G-code export");
    auto original     = w.preview();
    auto visible      = [&] { return adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(w.window())); };
    auto current_form = [&](const char* title) {
        pump(440);
        auto dialog = visible();
        if (dialog && ADW_IS_ALERT_DIALOG(dialog))
            throw std::runtime_error(adw_alert_dialog_get_body(ADW_ALERT_DIALOG(dialog)));
        require(dialog && !g_strcmp0(adw_dialog_get_title(dialog), title), std::string("Expected dialog ") + title);
        return GTK_WIDGET(dialog);
    };
    auto sent            = App::fs::path(g_get_user_config_dir()) / "sent.gcode";
    auto connect_printer = [&] {
        activate_at(w.widget("print"), 0.5, "Print action inaccessible");
        auto setup = current_form("Send to Printer");
        auto hosts = row(setup, "Printer IP addresses");
        require(hosts && GTK_IS_EDITABLE(hosts), "Missing IP address field");
        auto check = adw_dialog_get_default_widget(ADW_DIALOG(setup));
        if (content_of(hosts).empty()) {
            require(!gtk_widget_get_sensitive(check), "Empty address is actionable");
            gtk_editable_set_text(GTK_EDITABLE(hosts), "192.168.10.42");
            capture(w, "lan-setup");
        }
        require(content_of(hosts) == "192.168.10.42", "Did not remember IP");
        require(gtk_widget_activate(check), "Cannot check address");
        pump(400);
        wait(w);
        return current_form("Review Print");
    };
    require(g_action_group_get_action_enabled(map, "print"), "Print disabled after slicing");
    auto review       = connect_printer();
    auto start_button = button_named(review, "Start Print");
    auto ready        = row(review, "Bed clear, nozzle and spools checked");
    require(start_button && !gtk_widget_is_sensitive(start_button) && ready, "Missing readiness check");
    capture(w, "lan-review");
    adw_dialog_close(ADW_DIALOG(review));
    pump(550);
    require(!App::fs::exists(sent), "Dismissal printed a plate");
    act("print");
    auto find = row(current_form("Send to Printer"), "Find Printers");
    require(find, "Missing printer discovery");
    adw_action_row_activate(ADW_ACTION_ROW(find));
    wait(w);
    auto chooser = current_form("Choose Printer");
    auto cloud   = row(chooser, "192.168.10.43");
    auto studio  = row(chooser, "Studio  ·  192.168.10.42");
    require(cloud && !gtk_widget_is_sensitive(cloud) && studio, "Incorrect discovery results");
    capture(w, "lan-chooser");
    adw_action_row_activate(ADW_ACTION_ROW(studio));
    review       = current_form("Review Print");
    start_button = button_named(review, "Start Print");
    ready        = row(review, "Bed clear, nozzle and spools checked");
    auto spool   = ADW_COMBO_ROW(descendant(review, ADW_TYPE_COMBO_ROW));
    require(spool && g_list_model_get_n_items(adw_combo_row_get_model(spool)) == 3, "Incompatible spool offered");
    adw_combo_row_set_selected(spool, 0);
    adw_switch_row_set_active(ADW_SWITCH_ROW(ready), true);
    require(!gtk_widget_is_sensitive(start_button), "Missing spool accepted");
    adw_combo_row_set_selected(spool, 1);
    pump(200);
    require(gtk_widget_is_sensitive(start_button) && gtk_widget_activate(start_button), "Cannot send plate");
    pump(490);
    wait(w);
    auto          monitor = current_form("Printer Status");
    std::ifstream received(sent, std::ios::binary);
    require(std::string((std::istreambuf_iterator<char>(received)), {}) == contents, "Network bytes differ from preview");
    require(row(monitor, "Printing") && row(monitor, "Nozzle and bed"), "Missing active printer status");
    capture(w, "lan-monitor");
    auto camera = icon_button(monitor, "camera-video-symbolic");
    require(camera && gtk_widget_activate(camera), "Camera unavailable");
    pump(500);
    auto picture = descendant(current_form("Printer Camera"), GTK_TYPE_PICTURE);
    require(picture && gtk_picture_get_paintable(GTK_PICTURE(picture)), "No simulated camera frame");
    adw_dialog_close(visible());
    pump(570);
    auto pause = button_named(monitor, "Pause…");
    require(pause && gtk_widget_activate(pause), "Cannot pause");
    pump(700);
    require(ADW_IS_ALERT_DIALOG(visible()), "Pause did not ask for confirmation");
    adw_dialog_close(visible());
    pump(570);
    require(!App::fs::exists(sent.parent_path() / "control"), "Dismissal sent printer command");
    require(gtk_widget_activate(pause), "Cannot reopen pause");
    pump(600);
    adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(visible()), "apply");
    adw_dialog_close(visible());
    pump(720);
    wait(w);
    monitor = current_form("Printer Status");
    require(row(monitor, "Paused") && button_named(monitor, "Resume…"), "Missing paused state");
    auto control = [&](const char* label, const char* state) {
        auto action = button_named(monitor, label);
        require(action && gtk_widget_activate(action), "Missing control");
        pump(650);
        require(ADW_IS_ALERT_DIALOG(visible()), "Control did not ask for confirmation");
        auto alert = ADW_ALERT_DIALOG(visible());
        require(!g_strcmp0(adw_alert_dialog_get_default_response(alert), "cancel"), "Unsafe default response");
        adw_alert_dialog_set_close_response(alert, "apply");
        adw_dialog_close(visible());
        pump(720);
        wait(w);
        monitor = current_form("Printer Status");
        require(row(monitor, state), "Printer state did not change");
    };
    control("Resume…", "Printing");
    control("Stop Print…", "Idle");
    adw_dialog_close(ADW_DIALOG(monitor));
    pump(550);
    require(w.preview() == original, "Printing changed the active slice");
    act("printers");
    auto history_link = row(current_form("LAN Printers"), "Print History");
    require(history_link, "Missing LAN history");
    adw_action_row_activate(ADW_ACTION_ROW(history_link));
    auto history_form = current_form("Print History");
    require(!row(history_form, "No local prints yet"), "Accepted job missing from history");
    capture(w, "lan-history");
    adw_dialog_close(ADW_DIALOG(history_form));
    pump(480);
    adw_dialog_close(visible());
    pump(480);
    review = connect_printer();
    adw_dialog_close(ADW_DIALOG(review));
    pump(480);

    w.open({output});
    wait(w);
    pump(700);
    auto viewer = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(w.window()));
    require(viewer && descendant(GTK_WIDGET(viewer), GTK_TYPE_GL_AREA), "Missing G-code viewer");
    require(!gtk_gl_area_get_error(GTK_GL_AREA(descendant(GTK_WIDGET(viewer), GTK_TYPE_GL_AREA))), "G-code viewer failed to render");
    capture(w, "viewer");
    adw_dialog_close(viewer);
    pump(700);
    require(w.preview() == original, "Inspection replaced the current slice");
    require(g_action_group_get_action_enabled(map, "export-package"), "No sliced 3MF available");
    auto package = App::fs::path(dir) / "print.gcode.3mf";
    w.export_result(package);
    wait(w);
    auto imported = App::open_project(package, {});
    require(imported.project.plate().parts.size() == 1, "Sliced project did not reopen");
    App::fs::remove(package);
    App::fs::remove(output);
    App::fs::remove(dir);
    pump(3000);
    gtk_range_set_value(GTK_RANGE(w.get("layers")), 115);
    adw_toggle_group_set_active(mode, 0);
    require(!gtk_widget_get_visible(w.widget("layer-bar")), "Prepare kept the layer controls");
    require(!g_action_group_get_action_enabled(map, "print"), "Prepare enabled send without review");
    activate_preview();
    require(!w.working() && w.preview() == original && gtk_widget_get_visible(w.widget("layer-bar")) &&
                gtk_range_get_value(GTK_RANGE(w.get("layers"))) == 115,
            "Reopening Preview did not reuse the selected layer");
    capture(w, "preview");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(w.get("isolate")), true);
    act("top");
    capture(w, "layer");
    auto plates = GTK_DROP_DOWN(w.get("plates"));
    gtk_drop_down_set_selected(plates, 0);
    require(!w.preview() && !g_action_group_get_action_enabled(map, "export") && !g_action_group_get_action_enabled(map, "export-package"),
            "Switching plates kept a stale job");
    require(w.project().plate().parts.front().name == "Key tag", "First plate lost its model");
    gtk_drop_down_set_selected(plates, 1);
    require(w.project().plate().parts.front().scale == 2, "Second plate lost its transforms");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(w.get("isolate")), false);
    act("slice");
    wait(w);
    require(w.preview() && w.preview()->layers.size() == 200, "Slicing after changing plates failed");
    sidebar(true);
    adw_spin_row_set_value(ADW_SPIN_ROW(row(w.widget("setup"), "Infill (%)")), 33);
    require(!w.preview() && !g_action_group_get_action_enabled(map, "export") && !g_action_group_get_action_enabled(map, "export-package"),
            "Outdated export enabled");
    require(adw_toggle_group_get_active(mode) == 0 && adw_toggle_get_enabled(preview), "Cannot preview updated settings");
    sidebar(false);
    act("remove-plate");
    act("home");
    adw_style_manager_set_color_scheme(adw_style_manager_get_default(), ADW_COLOR_SCHEME_FORCE_DARK);
    pump(400);
    capture(w, "dark");
    activate_preview();
    require(!gtk_widget_is_sensitive(GTK_WIDGET(mode)), "Preview enabled while slicing");
    act("cancel");
    wait(w);
    require(!w.preview() && adw_toggle_group_get_active(mode) == 0 && !g_action_group_get_action_enabled(map, "export"),
            "Cancelling Preview did not restore Prepare");
    pump(1800);
    activate_preview();
    wait(w);
    require(w.preview() && !w.preview()->paths.empty() && w.preview()->layers.back().z == 3, "Key tag slice failed");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(w.get("isolate")), false);
    gtk_range_set_value(GTK_RANGE(w.get("layers")), w.preview()->layers.size() * 0.8);
    act("fit");
    capture(w, "tag-preview");
    g_autofree char* folder = g_dir_make_tmp("anycubic-project-XXXXXX", nullptr);
    require(folder, "Cannot create project folder");
    auto project = App::fs::path(folder) / "reopen.3mf";
    App::save_project(project, w.project());
    w.open({project});
    pump(800);
    auto confirm = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(w.window()));
    require(confirm && ADW_IS_ALERT_DIALOG(confirm), "Missing unsaved changes prompt");
    adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(confirm), "discard");
    adw_dialog_close(confirm);
    pump(800);
    wait(w);
    require(!w.preview() && w.project().plate().parts.size() == 1, "Reopening project failed");
    act("rotate");
    act("save");
    wait(w);
    require(App::open_project(project, {}).project.plate().parts.front().rotation.z() == 90, "Saved rotation missing");
    App::fs::remove(project);
    App::fs::remove(folder);
    act("save-setup");
    act("new");
    require(w.project().plate().parts.empty() && w.project().overrides.at("sparse_infill_density") == "33",
            "New project lost the chosen print setup");
    act("shortcuts");
    pump(700);
    auto shortcuts = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(w.window()));
    require(ADW_IS_SHORTCUTS_DIALOG(shortcuts), "Missing keyboard shortcuts");
    adw_dialog_close(shortcuts);
    pump(450);
    auto form = [&](const char* name, const char* snapshot, bool apply) {
        act(name);
        pump(360);
        auto dialog = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(w.window()));
        require(dialog && !ADW_IS_ALERT_DIALOG(dialog), std::string("Missing form ") + name);
        if (auto combo = descendant(GTK_WIDGET(dialog), ADW_TYPE_COMBO_ROW)) {
            const char* text = adw_action_row_get_subtitle(ADW_ACTION_ROW(combo));
            require(text && *text, std::string("Empty dropdown in ") + name);
        }
        if (snapshot)
            capture(w, snapshot);
        if (apply) {
            auto button = adw_dialog_get_default_widget(dialog);
            require(button && gtk_widget_activate(button), std::string("Cannot apply ") + name);
        } else
            adw_dialog_close(dialog);
        pump(650);
        wait(w);
        require(!adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(w.window())), std::string("Failed form ") + name);
    };
    form("shape", "shape", true);
    require(w.project().plate().parts.size() == 1, "Shape creation failed");
    form("slots", "slots", true);
    form("variable-layers", "adaptive", true);
    require(!w.project().plate().parts.front().curve.empty(), "Missing adaptive height curve");
    act("undo");
    form("output", "output", false);
    act("duplicate");
    act("select-all");
    act("compare-models");
    pump(400);
    auto table = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(w.window()));
    require(table, "Missing model comparison");
    auto first_spin = descendant(GTK_WIDGET(table), ADW_TYPE_SPIN_ROW);
    require(first_spin, "Missing model setting");
    adw_spin_row_set_value(ADW_SPIN_ROW(first_spin), 22);
    capture(w, "comparison");
    gtk_widget_activate(adw_dialog_get_default_widget(table));
    pump(750);
    require(w.project().plate().parts[0].overrides.at("sparse_infill_density") == "22", "Model override not applied");
    require(w.project().plate().parts[1].overrides.empty(), "Model override leaked to a different object");
    act("undo");
    act("select-all");
    form("assemble", "assemble", true);
    require(w.project().plate().parts.at(0).volumes.size() == 2, "Assembly lost a part");
    form("parts", "parts", true);
    auto original_triangles = w.project().plate().parts.front().mesh->size();
    form("refine", nullptr, true);
    require(w.project().plate().parts.front().mesh->size() == original_triangles * 4, "Refinement failed");
    act("undo");
    act("separate");
    wait(w);
    require(w.project().plate().parts.size() == 2, "Cannot separate assembly");
    act("select-all");
    act("delete");
    form("shape", nullptr, true);
    form("resize", "dimensions", true);
    form("plane-cut", "cut", true);
    require(w.project().plate().parts.size() == 2, "Cut failed");
    act("undo");
    require(w.project().plate().parts.size() == 1, "Geometry undo failed");
    act("copy");
    act("add-plate");
    act("paste");
    require(w.project().plate().parts.size() == 1, "Clipboard failed");
    act("lock");
    require(!g_action_group_get_action_enabled(map, "delete"), "Can edit locked plate");
    act("lock");
    auto slot = ADW_COMBO_ROW(row(w.widget("models"), "Filament slot"));
    adw_combo_row_set_selected(slot, 1);
    act("order");
    pump(400);
    auto order = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(w.window()));
    require(order, "Missing order dialog");
    gtk_editable_set_text(GTK_EDITABLE(row(GTK_WIDGET(order), "First layer")), "2 1");
    gtk_editable_set_text(GTK_EDITABLE(row(GTK_WIDGET(order), "Slot order")), "1 2");
    capture(w, "order");
    gtk_widget_activate(adw_dialog_get_default_widget(order));
    pump(730);
    require(w.project().plate().layer_orders.size() == 1, "Layer order missing");
    require(w.project().plate().first_order.front() == 2, "First layer order missing");
    act("undo");
    act("undo");
    form("object-options", "local-settings", false);
    form("paint", "paint", false);
    form("calibrate", "calibration", true);
    require(w.project().plates.size() == 5 && w.project().active == 2, "Calibration plates missing");
    auto key   = w.project().plate().overrides.begin()->first;
    auto value = [&](size_t i) { return std::stod(w.project().plates.at(i).overrides.at(key)); };
    require(value(2) < value(3) && value(3) < value(4), "Calibration did not vary the requested parameter");
    act("undo");
    require(w.project().plates.size() == 2 && w.project().active == 1, "Calibration was not one undo step");
    form("preferences", nullptr, false);
    act("versions");
    wait(w);
    auto versions = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(w.window()));
    require(versions && row(GTK_WIDGET(versions), "Profile bundle"), "Missing profile version");
    capture(w, "versions");
    adw_dialog_close(versions);
    pump(480);
    form("printers", "printers", false);
    act("slice-all");
    wait(w);
    require(w.preview() && w.preview()->layers.size() == 100, "Batch slice failed");
    auto second = w.preview();
    gtk_drop_down_set_selected(plates, 0);
    pump(200);
    require(w.preview() && w.preview() != second, "First plate slice missing");
    gtk_drop_down_set_selected(plates, 1);
    pump(200);
    require(w.preview() == second, "Second plate did not reuse cached result");
    act("diagnostics");
    pump(400);
    auto options = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(w.window()));
    require(options, "Preview options did not open");
    adw_combo_row_set_selected(ADW_COMBO_ROW(row(GTK_WIDGET(options), "Color by")), 2);
    capture(w, "diagnostics");
    gtk_widget_activate(adw_dialog_get_default_widget(options));
    pump(730);
    require(gtk_widget_get_visible(w.widget("scale-key")) &&
                std::string(gtk_label_get_text(GTK_LABEL(w.get("scale-text")))).find("300 mm/s") != std::string::npos,
            "Wrong speed legend");
    act("trace");
    require(gtk_widget_get_visible(w.widget("trace-bar")), "Missing trace controls");
    gtk_range_set_value(GTK_RANGE(w.get("moves")), 2);
    require(*gtk_label_get_text(GTK_LABEL(w.get("move-code"))), "Trace command missing");
    capture(w, "trace");
    act("trace");
    require(!gtk_widget_get_visible(w.widget("trace-bar")), "Cannot close trace");
    form("statistics", "statistics", false);
    form("layer-action", "actions", true);
    require(!w.preview() && !w.project().plate().changes.empty(), "Layer action did not invalidate results");
    gtk_drop_down_set_selected(plates, 0);
    pump(230);
    require(w.preview(), "Editing the other plate discarded this result");
    adw_toggle_group_set_active(mode, 0);
    act("fit");
    act("top");
    form("paint", nullptr, true);
    require(g_action_group_get_action_enabled(map, "cancel"), "Paint stopped because a preview was cached");
    auto before     = w.project().plate().parts.front().position;
    auto drag_model = [&] {
        for (unsigned i = 0; i < g_list_model_get_n_items(controllers); ++i) {
            g_autoptr(GObject) controller = G_OBJECT(g_list_model_get_item(controllers, i));
            if (!GTK_IS_GESTURE_DRAG(controller) || gtk_gesture_single_get_button(GTK_GESTURE_SINGLE(controller)) != 1)
                continue;
            g_signal_emit_by_name(controller, "drag-begin", gtk_widget_get_width(canvas) * .5 - 12, gtk_widget_get_height(canvas) * .5 - 4);
            g_signal_emit_by_name(controller, "drag-update", 24., 8.);
            g_signal_emit_by_name(controller, "drag-end", 24., 8.);
            wait(w);
            return;
        }
        throw std::runtime_error("Missing primary drag handler");
    };
    drag_model();
    require(!w.preview() && !w.project().plate().parts.front().facets.empty(), "Paint gesture did not mark a surface");
    require(w.project().plate().parts.front().position == before, "Painting moved the model");
    capture(w, "painted");
    g_signal_emit_by_name(w.get("notice"), "button-clicked");
    require(!g_action_group_get_action_enabled(map, "cancel"), "Done kept paint enabled");
    act("undo");
    require(w.project().plate().parts.front().facets.empty(), "Undo did not remove the stroke");
    act("fit");
    act("top");
    act("handles");
    act("labels");
    capture(w, "handles");
    for (unsigned i = 0; i < g_list_model_get_n_items(controllers); ++i) {
        g_autoptr(GObject) controller = G_OBJECT(g_list_model_get_item(controllers, i));
        if (!GTK_IS_GESTURE_DRAG(controller) || gtk_gesture_single_get_button(GTK_GESTURE_SINGLE(controller)) != 1)
            continue;
        g_signal_emit_by_name(controller, "drag-begin", gtk_widget_get_width(canvas) * .5 + 68, gtk_widget_get_height(canvas) * .5);
        g_signal_emit_by_name(controller, "drag-update", 22., 16.);
        g_signal_emit_by_name(controller, "drag-end", 22., 16.);
        break;
    }
    auto after = w.project().plate().parts.front().position;
    require(after.x() > before.x() && after.y() == before.y(), "X handle did not constrain movement");
    act("undo");
    act("handles");
    act("labels");
    act("measure");
    drag_model();
    require(w.project().plate().parts.front().position == before, "Measuring moved the model");
    act("cancel");
    require(!g_action_group_get_action_enabled(map, "cancel"), "Escape kept measurement enabled");
    auto output_settings = [&](bool reset) {
        act("output");
        pump(400);
        auto dialog = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(w.window()));
        require(dialog, "Missing output settings");
        auto root = GTK_WIDGET(dialog);
        if (!reset) {
            auto editor = descendant(root, GTK_TYPE_TEXT_VIEW);
            require(editor, "Missing editable command");
            gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(editor)), "; test only", -1);
        }
        auto toggle = row(root, reset ? "Restore printer defaults" : "I have reviewed all custom commands");
        adw_switch_row_set_active(ADW_SWITCH_ROW(toggle), true);
        gtk_widget_activate(adw_dialog_get_default_widget(dialog));
        pump(740);
    };
    output_settings(false);
    require(w.project().commands_approved && w.project().commands.at("machine_start_gcode") == "; test only", "Command review failed");
    output_settings(true);
    require(!w.project().commands_approved && w.project().commands.empty(), "Reset retained commands");
    std::cout << "UI and engine checks passed" << std::endl;
}
} // namespace

int main()
{
    // Never use the developer's saved setup, icon extensions or custom GTK styles.
    g_autofree char* config = g_dir_make_tmp("anycubic-config-XXXXXX", nullptr);
    if (!config)
        return 1;
    g_setenv("XDG_CONFIG_HOME", config, true);
    if (g_getenv("SLICER_TEST_GERMAN")) {
        App::fs::path folder = App::fs::path(config) / "anycubic-gnome";
        App::fs::create_directories(folder);
        std::ofstream(folder / "language") << "de";
    }
    g_setenv("ANYCUBIC_LAN_PYTHON", "python3", true);
    Gnome::setup_language();
    if (!g_getenv("WAYLAND_DISPLAY") || !gtk_init_check()) {
        std::cerr << "No Wayland display. Run scripts/test-gnome-wayland.sh for headless testing.\n";
        return 77;
    }
    const char *profiles = g_getenv("ANYCUBIC_PROFILES"), *engine = g_getenv("ANYCUBIC_ENGINE");
    if (!App::fs::exists(profiles ? profiles : "/usr/share/AnycubicSlicerNext/resources/profiles/Anycubic") ||
        !App::fs::exists(engine ? engine : "/usr/bin/AnycubicSlicerNext"))
        return 77;
    g_autoptr(AdwApplication) app = adw_application_new("io.github.anycubic.Slicer.Tests", G_APPLICATION_NON_UNIQUE);
    if (!g_application_register(G_APPLICATION(app), nullptr, nullptr))
        return 1;
    g_object_set(gtk_settings_get_default(), "gtk-icon-theme-name", "Adwaita", "gtk-decoration-layout", ":minimize,maximize,close", nullptr);
    adw_style_manager_set_color_scheme(adw_style_manager_get_default(), ADW_COLOR_SCHEME_FORCE_LIGHT);
    try {
        Window w(GTK_APPLICATION(app));
        w.present();
        pump(450);
        if (g_getenv("SLICER_TEST_GERMAN")) {
            require(row(w.widget("setup"), "Druckermodell"), "Missing German C++ translation");
            require(g_strcmp0(adw_toggle_get_label(ADW_TOGGLE(w.get("preview-toggle"))), "Vorschau") == 0,
                    "Missing German builder translation");
            g_action_group_activate_action(G_ACTION_GROUP(w.window()), "sample", nullptr);
            capture(w, "de");
        } else
            exercise(w);
        gtk_window_destroy(w.window());
        App::fs::remove_all(config);
    } catch (const std::exception& e) {
        std::cerr << e.what() << std::endl;
        return 1;
    }
}
