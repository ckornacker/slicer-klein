// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// Capture the images in docs/images from the real application. Run
// scripts/update-screenshots.sh. It is not part of the test suite.
#include "gnome/Window.hpp"
#include "MockPrinter.hpp"
#include "mcp/Connection.hpp"
#include <iostream>
#include <nlohmann/json.hpp>
#include <stdexcept>

using namespace SlicerKlein;
using Gnome::Window;

namespace {
void require(bool ok, const char* message)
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

void act(Window& w, const char* name)
{
    auto group = G_ACTION_GROUP(w.window());
    require(g_action_group_get_action_enabled(group, name), name);
    g_action_group_activate_action(group, name, nullptr);
    pump(600);
    for (int i = 0; i < 1500 && w.working(); ++i)
        pump(40);
    require(!w.working(), "Job timed out");
    pump(2500); // Let toasts and transitions finish.
}

GtkWidget* row(GtkWidget* root, const char* label)
{
    if (ADW_IS_PREFERENCES_ROW(root) && !g_strcmp0(adw_preferences_row_get_title(ADW_PREFERENCES_ROW(root)), label))
        return root;
    for (auto child = gtk_widget_get_first_child(root); child; child = gtk_widget_get_next_sibling(child))
        if (auto match = row(child, label))
            return match;
    return nullptr;
}

// Render the window in 1.5 times its size with rounded corners and a soft shadow,
// on a transparent background that suits light and dark pages. Skip the frame
// that GTK draws around the content on a display without a compositor.
void save(Window& w, const App::fs::path& path)
{
    constexpr float margin = 28, scale = 1.5;
    auto            widget = gtk_widget_get_first_child(GTK_WIDGET(w.window()));
    const float     width = gtk_widget_get_width(widget), height = gtk_widget_get_height(widget);
    auto            snapshot = gtk_snapshot_new();
    graphene_rect_t frame    = GRAPHENE_RECT_INIT(margin, margin, width, height);
    GskRoundedRect  outline;
    gsk_rounded_rect_init_from_rect(&outline, &frame, 15);
    const GdkRGBA shadow{0, 0, 0, .32f};
    gtk_snapshot_scale(snapshot, scale, scale);
    gtk_snapshot_append_outset_shadow(snapshot, &outline, &shadow, 0, 4, 0, 20);
    gtk_snapshot_push_rounded_clip(snapshot, &outline);
    // The window itself paints this color behind its content (window_bg_color).
    GdkRGBA background;
    gdk_rgba_parse(&background, adw_style_manager_get_dark(adw_style_manager_get_default()) ? "#222226" : "#fafafb");
    gtk_snapshot_append_color(snapshot, &background, &frame);
    graphene_point_t origin = GRAPHENE_POINT_INIT(margin, margin);
    gtk_snapshot_translate(snapshot, &origin);
    g_autoptr(GdkPaintable) paintable = gtk_widget_paintable_new(widget);
    gdk_paintable_snapshot(paintable, snapshot, width, height);
    gtk_snapshot_pop(snapshot);
    g_autoptr(GskRenderNode) node = gtk_snapshot_free_to_node(snapshot);
    require(node, "Nothing to render");
    graphene_rect_t page          = GRAPHENE_RECT_INIT(0, 0, scale * (width + 2 * margin), scale * (height + 2 * margin));
    g_autoptr(GdkTexture) texture = gsk_renderer_render_texture(gtk_native_get_renderer(GTK_NATIVE(w.window())), node, &page);
    require(gdk_texture_save_to_png(texture, path.c_str()), "Cannot write image");
    std::cout << path << std::endl;
}

// Make the example in the README with the same tools that a client uses.
App::fs::path make_tray(const App::fs::path& folder)
{
    using Json = nlohmann::json;
    App::Automation::Connection connection(folder);
    std::atomic_bool            stop{false};
    auto                        call = [&](const char* name, Json args) {
        auto reply = Json::parse(
            connection.invoke(Json{{"version", App::Automation::bridge_version}, {"name", name}, {"arguments", args}}.dump(), stop));
        if (reply.contains("error"))
            throw std::runtime_error(reply.at("error").get<std::string>());
        return reply;
    };
    auto project  = call("workspace_create", Json::object());
    auto revision = [&](const Json& state) {
        return Json{{"workspace_id", project.at("workspace_id")},
                    {"document_id", state.at("document_id")},
                    {"expected_generation", state.at("generation")}};
    };
    auto edit              = revision(project);
    edit["operations"]     = Json::parse(R"([
        {"op":"shape", "kind":"tray", "as":"tray", "name":"Screw tray", "width_mm":100, "length_mm":60, "height_mm":25, "wall_mm":2},
        {"op":"emboss", "target":"tray", "side":"front", "text":"SCREWS", "height_mm":12, "depth_mm":1.2}
    ])");
    auto commit            = revision(project);
    commit["draft_id"]     = call("edit_preview", edit).at("draft_id");
    commit["operation_id"] = "tray";
    auto save              = revision(call("edit_commit", commit));
    save["path"]           = "Screw tray.3mf";
    call("project_save", save);
    return folder / "Screw tray.3mf";
}
} // namespace

int main(int argc, char** argv)
{
    if (argc != 2)
        return 2;
    const App::fs::path folder = argv[1];
    g_autofree char*    config = g_dir_make_tmp("slicer-klein-config-XXXXXX", nullptr);
    g_setenv("XDG_CONFIG_HOME", config, true);
    g_setenv("LANGUAGE", "en", true);
    Gnome::setup_language();
    if (!config || !gtk_init_check())
        return 1;
    g_autoptr(AdwApplication) app = adw_application_new("io.github.ckornacker.SlicerKlein", G_APPLICATION_NON_UNIQUE);
    g_application_register(G_APPLICATION(app), nullptr, nullptr);
    g_object_set(gtk_settings_get_default(), "gtk-icon-theme-name", "Adwaita", "gtk-font-name", "Adwaita Sans 11", "gtk-decoration-layout",
                 ":minimize,maximize,close", nullptr);
    auto style = [](AdwColorScheme scheme) {
        adw_style_manager_set_color_scheme(adw_style_manager_get_default(), scheme);
        pump(700);
    };
    try {
        style(ADW_COLOR_SCHEME_FORCE_LIGHT);
        // The in-memory printer keeps the tool away from the network.
        Window w(GTK_APPLICATION(app), std::make_unique<Test::MockPrinter>());
        gtk_window_set_default_size(w.window(), 1100, 720);
        w.present();
        pump(900);
        const auto stand = App::fs::path(config) / "Tablet stand.obj";
        App::fs::copy_file(App::fs::path(TEST_DATA_DIR) / "tablet-stand.obj", stand);
        w.open({stand}, Window::OpenMode::AddModels);
        pump(1500);
        act(w, "fit");
        save(w, folder / "prepare-light.png");
        style(ADW_COLOR_SCHEME_FORCE_DARK);
        save(w, folder / "prepare-dark.png");
        style(ADW_COLOR_SCHEME_FORCE_LIGHT);

        act(w, "slice");
        require(w.preview(), "Missing slice");
        gtk_range_set_value(GTK_RANGE(w.get("layers")), w.preview()->layers.size() * .55);
        pump(600);
        save(w, folder / "preview.png");

        act(w, "new");
        auto dialog = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(w.window()));
        require(ADW_IS_ALERT_DIALOG(dialog), "Expected the save question");
        adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(dialog), "discard");
        adw_dialog_close(dialog);
        pump(900);
        act(w, "sample");
        act(w, "emboss");
        dialog = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(w.window()));
        require(dialog, "Missing design dialog");
        gtk_editable_set_text(GTK_EDITABLE(row(GTK_WIDGET(dialog), "Text")), "Kobra 4");
        adw_spin_row_set_value(ADW_SPIN_ROW(row(GTK_WIDGET(dialog), "Letter height (mm)")), 7);
        adw_spin_row_set_value(ADW_SPIN_ROW(row(GTK_WIDGET(dialog), "Horizontal offset (mm)")), 5);
        pump(3000);
        save(w, folder / "design.png");
        adw_dialog_close(dialog);
        pump(900);

        act(w, "undo");
        w.open({make_tray(config)});
        pump(3000);
        act(w, "fit");
        save(w, folder / "agent.png");
        gtk_window_destroy(w.window());
        pump(300);
    } catch (const std::exception& e) {
        std::cerr << e.what() << std::endl;
        return 1;
    }
    App::fs::remove_all(config);
}
