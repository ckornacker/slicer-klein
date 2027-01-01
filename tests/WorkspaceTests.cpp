// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#ifdef KLEIN_CATCH2_V3
#include <catch2/catch_approx.hpp>
#include <catch2/catch_session.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;
#else
#define CATCH_CONFIG_RUNNER
#include <catch2/catch.hpp>
static auto ContainsSubstring(const std::string& value) { return Catch::Matchers::Contains(value); }
#endif
#include "application/Anycubic.hpp"
#include "application/Controller.hpp"
#include "application/Geometry.hpp"
#include "application/lan/Protocol.hpp"
#include "application/Process.hpp"
#include "application/Slicing.hpp"
#include <archive.h>
#include <archive_entry.h>
#include <nlohmann/json.hpp>
#include <fstream>
#include <iostream>
#include <limits>
#include <optional>
#include <thread>

using namespace SlicerKlein::App;

namespace {
struct Temp
{
    fs::path path;
    Temp()
    {
        std::string name = (fs::temp_directory_path() / "gnome-test-XXXXXX").string();
        if (!mkdtemp(name.data()))
            throw std::runtime_error("Cannot create test directory.");
        path = name;
    }
    ~Temp()
    {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};
const fs::path cube   = fs::path(TEST_DATA_DIR) / "20mm_cube.obj";
const fs::path vendor = Anycubic::profiles();
const fs::path engine = Anycubic::engine();
} // namespace

int main(int argc, char** argv)
{
    if (argc == 2 && std::string(argv[1]) == "[installed]" && (!fs::exists(vendor) || !fs::exists(engine))) {
        std::cerr << "Set ANYCUBIC_PROFILES and ANYCUBIC_ENGINE to run the installed profile checks.\n";
        return 77;
    }
    return Catch::Session().run(argc, argv);
}

TEST_CASE("Programs of the system start without the settings of an AppImage")
{
    const std::map<std::string, const char*> bundled     = {{"SLICER_KLEIN_PROGRAMS", "/tmp/.mount_klein/usr/bin"},
                                                            {"APPDIR", "/tmp/.mount_klein"},
                                                            {"XDG_DATA_DIRS", "/tmp/.mount_klein/usr/share:/usr/share"},
                                                            {"KLEIN_TEST_ONLY", "/tmp/.mount_klein/usr/lib"},
                                                            {"KLEIN_TEST_OTHER", "/tmp/.mount_kleiner:a b"},
                                                            {"GST_REGISTRY_1_0", "/home/user/.cache/registry"}};
    auto                                     environment = [] {
        g_autoptr(GSubprocessLauncher) launcher = system_launcher(G_SUBPROCESS_FLAGS_STDOUT_PIPE);
        g_autoptr(GSubprocess) child = g_subprocess_launcher_spawn(launcher, nullptr, "/usr/bin/env", nullptr);
        g_autofree char* text = nullptr;
        REQUIRE((child && g_subprocess_communicate_utf8(child, nullptr, nullptr, &text, nullptr, nullptr)));
        return "\n" + std::string(text);
    };
    std::map<std::string, std::optional<std::string>> before;
    for (auto& [name, value] : bundled) {
        if (auto old = g_getenv(name.c_str()))
            before[name] = old;
        else
            before[name] = std::nullopt;
        g_setenv(name.c_str(), value, true);
    }
    auto inside = environment();
    auto folder = program_directory();
    g_unsetenv("SLICER_KLEIN_PROGRAMS");
    auto outside = environment();
    for (auto& [name, value] : before)
        value ? g_setenv(name.c_str(), value->c_str(), true) : (g_unsetenv(name.c_str()), true);
    CHECK(folder == "/tmp/.mount_klein/usr/bin");
    CHECK(inside.find("\nXDG_DATA_DIRS=/usr/share\n") != std::string::npos);
    CHECK(inside.find("\nKLEIN_TEST_OTHER=/tmp/.mount_kleiner:a b\n") != std::string::npos);
    CHECK(inside.find("/tmp/.mount_klein/") == std::string::npos);
    for (auto name : {"SLICER_KLEIN_PROGRAMS=", "APPDIR=", "KLEIN_TEST_ONLY=", "GST_REGISTRY_1_0="})
        CHECK(inside.find("\n" + std::string(name)) == std::string::npos);
    // Another program may run from an AppImage and start an installed Slicer Klein.
    CHECK(outside.find("\nXDG_DATA_DIRS=/tmp/.mount_klein/usr/share:/usr/share\n") != std::string::npos);
}

TEST_CASE("Plate edits preserve independent identities, locks and layer command approval")
{
    Project p;
    REQUIRE_THROWS(remove_plate(p));
    p.plate().parts.push_back(sample_part());
    p.plate().locked = true;
    REQUIRE_THROWS(set_layer_action(p, 0.2, 1, {}));
    append_plate(p, "Copy", true);
    REQUIRE_FALSE(p.plate().locked);
    REQUIRE(p.plate().id != p.plates.front().id);
    REQUIRE(p.plate().parts.front().id != p.plates.front().parts.front().id);
    auto copy = p.plate().id;
    append_plate(p, "Blank");
    REQUIRE(p.plate().parts.empty());
    remove_plate(p);
    move_plate(p, 0);
    REQUIRE(p.plates.front().id == copy);
    REQUIRE(p.active == 0);
    move_plate(p, 1);
    REQUIRE(p.plate().id == copy);
    REQUIRE_THROWS(move_plate(p, 2));
    p.commands_approved = true;
    set_layer_action(p, 0.2, 0, {});
    REQUIRE(p.plate().changes.at(0.2) == 0);
    REQUIRE_THROWS(set_layer_action(p, 0.2, 2, "G4"));
    REQUIRE(p.plate().changes.size() == 1);
    set_layer_action(p, 0.2, {}, "G4");
    REQUIRE_FALSE(p.commands_approved);
    REQUIRE(p.plate().changes.empty());
    REQUIRE(p.plate().custom.at(0.2) == "G4");
    set_layer_action(p, 0.2, {}, {});
    REQUIRE(p.plate().custom.empty());
    p.plate().locked = true;
    REQUIRE_THROWS(remove_plate(p));
}

TEST_CASE("Slice publication verifies the entire batch before replacing any cached plate")
{
    History h;
    REQUIRE_THROWS(SlicePlan(h, std::nullopt));
    h.project.plate().parts.push_back(sample_part());
    append_plate(h.project, "Second", true);
    append_plate(h.project, "Empty");
    SlicePlan all(h, std::nullopt);
    Results   batch{{0, std::make_shared<Result>()}, {1, std::make_shared<Result>()}};
    Results   previous{{0, std::make_shared<Result>()}, {1, std::make_shared<Result>()}};
    auto      cache = previous;
    SECTION("Partial, unexpected or null results")
    {
        REQUIRE_THROWS(all.publish(h, cache, {{0, batch.at(0)}}));
        REQUIRE_THROWS(all.publish(h, cache, {{0, batch.at(0)}, {2, batch.at(1)}}));
        REQUIRE_THROWS(all.publish(h, cache, {{0, batch.at(0)}, {1, nullptr}}));
    }
    SECTION("Stale generation")
    {
        h.commit(h.project);
        REQUIRE_THROWS(all.publish(h, cache, batch));
    }
    SECTION("Replaced plate with identical inputs")
    {
        h.project.plates[1].id = session_id();
        REQUIRE_THROWS(all.publish(h, cache, batch));
    }
    SECTION("Changed inputs")
    {
        h.project.plates[1].parts.front().scale = 2;
        REQUIRE_THROWS(all.publish(h, cache, batch));
    }
    SECTION("Single plate preserves unrelated cached outputs")
    {
        SlicePlan(h, 0).publish(h, cache, {{0, batch.at(0)}});
        REQUIRE(cache.at(0) == batch.at(0));
        REQUIRE(cache.at(1) == previous.at(1));
        all.publish(h, cache, batch);
        REQUIRE(cache == batch);
        return;
    }
    REQUIRE(cache == previous);
}

TEST_CASE("Positions, scale, history and saved revision")
{
    History h;
    Project next      = h.project;
    Part    part      = load_mesh(cube);
    part.scale        = 2;
    part.rotation.x() = 90;
    REQUIRE(part.bounds().sizes().isApprox(Vec(40, 40, 40)));
    next.plate().parts = {part, part};
    Vec bed(260, 260, 260);
    REQUIRE_FALSE(next.plate().issue(bed).empty());
    next.plate().arrange(bed);
    REQUIRE(next.plate().issue(bed).empty());
    h.commit(next);
    REQUIRE(h.dirty());
    h.mark_saved();
    h.undo();
    REQUIRE(h.dirty());
    REQUIRE(h.project.plate().parts.empty());
    h.redo();
    REQUIRE_FALSE(h.dirty());
    REQUIRE(h.project.plate().parts.size() == 2);
}

TEST_CASE("A new project from a file starts unsaved with no undo or redo history")
{
    History h;
    h.commit({});
    h.commit({});
    h.undo();
    Project copy;
    copy.plate().name = "Imported";
    h.open(copy, false);
    REQUIRE(h.dirty());
    REQUIRE_FALSE(h.can_undo());
    REQUIRE_FALSE(h.can_redo());
    h.commit({});
    h.undo();
    REQUIRE(h.project.plate().name == "Imported");
    REQUIRE(h.dirty());
    h.mark_saved();
    REQUIRE_FALSE(h.dirty());
    h.open(copy);
    REQUIRE_FALSE(h.dirty());
}

TEST_CASE("Round trip two plates and transforms through 3MF and binary STL")
{
    Temp    temp;
    Project p;
    auto    part = load_mesh(cube);
    part.place(80, 50);
    part.rotation.z() = 35;
    part.scale        = 0.75;
    p.plate().parts.push_back(part);
    p.plates.push_back({"Other", {sample_part()}, 0});
    p.active                  = 1;
    p.overrides["wall_loops"] = "4";
    save_project(temp.path / "test.3mf", p);
    auto copy = open_project(temp.path / "test.3mf", {}).project;
    REQUIRE(copy.active == 1);
    REQUIRE(copy.plate().name == "Other");
    REQUIRE(copy.overrides == p.overrides);
    REQUIRE(copy.plates[0].parts[0].transform().isApprox(part.transform()));
    write_stl(temp.path / "test.stl", part);
    auto loaded = load_mesh(temp.path / "test.stl");
    REQUIRE(loaded.bounds().sizes().isApprox(part.bounds().sizes()));
}

namespace {
using Json = nlohmann::json;

std::map<std::string, std::string> package_files(const fs::path& path)
{
    std::map<std::string, std::string>                     files;
    std::unique_ptr<archive, decltype(&archive_read_free)> reader(archive_read_new(), archive_read_free);
    archive_read_support_format_zip(reader.get());
    REQUIRE(archive_read_open_filename(reader.get(), path.c_str(), 65536) == ARCHIVE_OK);
    archive_entry* entry;
    while (archive_read_next_header(reader.get(), &entry) == ARCHIVE_OK) {
        auto& text = files[archive_entry_pathname(entry)];
        text.resize(archive_entry_size(entry));
        REQUIRE(archive_read_data(reader.get(), text.data(), text.size()) == ssize_t(text.size()));
    }
    return files;
}

void check_project(const Project& actual, const Project& expected)
{
    CHECK(actual.machine == expected.machine);
    CHECK(actual.process == expected.process);
    CHECK(actual.filament == expected.filament);
    CHECK(actual.colors == expected.colors);
    CHECK(actual.materials == expected.materials);
    CHECK(actual.overrides == expected.overrides);
    CHECK(actual.commands == expected.commands);
    CHECK_FALSE(actual.commands_approved);
    CHECK(actual.active == expected.active);
    REQUIRE(actual.plates.size() == expected.plates.size());
    for (size_t i = 0; i < expected.plates.size(); ++i) {
        CAPTURE(i);
        auto& a = actual.plates[i];
        auto& b = expected.plates[i];
        CHECK(a.name == b.name);
        CHECK(a.locked == b.locked);
        CHECK(a.bed_type == b.bed_type);
        CHECK(a.overrides == b.overrides);
        CHECK(a.changes == b.changes);
        CHECK(a.custom == b.custom);
        CHECK(a.first_order == b.first_order);
        CHECK(a.layer_orders == b.layer_orders);
        CHECK(a.purge == b.purge);
        CHECK(a.tower_x == b.tower_x);
        CHECK(a.tower_y == b.tower_y);
        REQUIRE(a.parts.size() == b.parts.size());
        for (size_t j = 0; j < b.parts.size(); ++j) {
            CAPTURE(j);
            auto& x = a.parts[j];
            auto& y = b.parts[j];
            CHECK(x.name == y.name);
            CHECK(x.source.empty());
            CHECK(*x.mesh == *y.mesh);
            CHECK(x.rotation == y.rotation);
            CHECK(x.position == y.position);
            CHECK(x.scale == y.scale);
            CHECK(x.slot == y.slot);
            CHECK(x.printable == y.printable);
            CHECK(x.overrides == y.overrides);
            CHECK(x.facets == y.facets);
            CHECK(x.curve == y.curve);
            REQUIRE(x.ranges.size() == y.ranges.size());
            for (size_t k = 0; k < y.ranges.size(); ++k) {
                CHECK(x.ranges[k].low == y.ranges[k].low);
                CHECK(x.ranges[k].high == y.ranges[k].high);
                CHECK(x.ranges[k].settings == y.ranges[k].settings);
            }
            REQUIRE(x.volumes.size() == y.volumes.size());
            for (size_t k = 0; k < y.volumes.size(); ++k) {
                CHECK(x.volumes[k].name == y.volumes[k].name);
                CHECK(x.volumes[k].triangles == y.volumes[k].triangles);
                CHECK(x.volumes[k].slot == y.volumes[k].slot);
                CHECK(x.volumes[k].role == y.volumes[k].role);
                CHECK(x.volumes[k].overrides == y.volumes[k].overrides);
            }
        }
    }
}

void project_round_trip(const Profiles* profiles)
{
    Project p;
    if (profiles)
        p = profiles->defaults();
    p.colors[2]         = slot_color(p, 2);
    p.materials[2]      = profiles ? profiles->compatible_slots(p).back() : "PLA & rot";
    p.materials[3]      = p.filament;
    p.overrides         = {{"wall_loops", profiles ? profiles->value(p, "wall_loops") : "3"},
                           {"sparse_infill_density", "28"},
                           {"filament_flow_ratio", "0.95"},
                           {"machine_max_speed_x", "80"}};
    p.commands          = {{"machine_start_gcode", "; KLEIN-START"}, {"machine_end_gcode", "; KLEIN-END"}};
    p.commands_approved = true;
    auto single         = load_mesh(cube);
    single.place(35, 40);
    single.volumes = {{"Einzelteil <ä>", single.mesh->size() / 3, Role::Solid, 2, {{"wall_loops", "3"}}}};
    auto copy      = single;
    copy.position  = Vec(35, 40, 20);
    copy.volumes.clear();
    p.plate().parts = {single, copy};
    p.plates.push_back({"Leer", {}, -1});
    p.plates.push_back({"Platte & \"Öl\"", {}, -1});
    p.active           = 2;
    auto& plate        = p.plate();
    plate.locked       = true;
    plate.bed_type     = "High Temp Plate";
    plate.overrides    = {{"wall_loops", "7"}, {"filament_flow_ratio", "1.02"}, {"spiral_mode", "1"}, {"print_sequence", "by object"}};
    plate.changes      = {{.412345678901, 0}, {3.8, 2}};
    plate.custom       = {{2.25, "; KLEIN-CUSTOM & <test>\nG4 P1"}};
    plate.first_order  = {2, 1};
    plate.layer_orders = {{3, 12, {1, 2}}, {16, 21, {2, 1}}};
    plate.purge        = {{1, 237}, {8, 205}};
    plate.tower_x      = 18.123456f;
    plate.tower_y      = 150.67891f;

    auto part                 = assemble({primitive(Shape::Box, 12, 12), primitive(Shape::Box, 6, 6)});
    part.name                 = "Körper <A> & \"B\"";
    part.position             = Vec(420.25f, -24, 5);
    part.rotation             = Vec(31, -42, 315);
    part.scale                = 1.125f;
    part.slot                 = 2;
    part.printable            = false;
    part.overrides            = {{"sparse_infill_density", "19"}};
    part.facets               = {{0, {2, 1, 2, 1}}, {13, {1, 2, 1, 2}}};
    part.volumes[0].name      = "Boden & Wand";
    part.volumes[0].slot      = 1;
    part.volumes[1].role      = Role::Modifier;
    part.volumes[1].overrides = {{"wall_loops", "5"}};
    part.ranges               = {{1.1234567f, 4.234567f, {{"sparse_infill_density", "34"}}}, {5, 6, {{"layer_height", "0.15"}}}};
    part.curve                = {{0, .2}, {.372338777719, .123456789012}, {1, .15}};
    plate.parts               = {part};
    if (profiles)
        REQUIRE_NOTHROW(profiles->validate(p));

    Temp    temp;
    auto    path    = temp.path / "full.3mf";
    Project current = p;
    for (bool approved : {true, false}) {
        CAPTURE(approved);
        save_project(path, current, ProjectFormat::Native, profiles);
        auto files  = package_files(path);
        auto extras = Json::parse(files.at("Metadata/slicer-klein.json"));
        auto keys   = [](const Json& object) {
            std::set<std::string> names;
            for (auto& item : object.items())
                names.insert(item.key());
            return names;
        };
        CHECK(keys(extras) == std::set<std::string>{"version", "active", "commands", "plates"});
        CHECK(extras.at("version") == 1);
        for (auto& info : extras.at("plates")) {
            CHECK(keys(info) == std::set<std::string>{"name", "overrides", "purge", "custom", "parts"});
            CHECK_FALSE(info.at("overrides").contains("print_sequence"));
            CHECK_FALSE(info.at("overrides").contains("spiral_mode"));
            for (auto& model : info.at("parts"))
                CHECK(keys(model) == std::set<std::string>{"id", "position", "rotation", "scale"});
        }
        auto settings = Json::parse(files.at("Metadata/project_settings.config"));
        CHECK(settings.at("wall_loops") == p.overrides.at("wall_loops"));
        CHECK(settings.at("filament_flow_ratio").at(0) == "0.95");
        CHECK(settings.at("sparse_infill_density") == "28%");
        auto& changed = settings.at("different_settings_to_system");
        REQUIRE(changed.size() == 5);
        CHECK(changed.at(0) == "sparse_infill_density;wall_loops");
        CHECK(changed.at(1) == "filament_flow_ratio");
        CHECK(changed.at(4) == (approved ? "machine_max_speed_x;machine_end_gcode;machine_start_gcode" : "machine_max_speed_x"));
        CHECK(files.at("Metadata/model_settings.config").find("Platte") == std::string::npos);
        auto& actions = files.at("Metadata/custom_gcode_per_layer.xml");
        CHECK((actions.find("KLEIN-CUSTOM") != std::string::npos) == approved);
        for (auto& [key, command] : p.commands) {
            if (approved)
                CHECK(settings.at(key) == command);
            else if (profiles)
                CHECK(settings.at(key) == profiles->value(p, key));
            else
                CHECK_FALSE(settings.contains(key));
        }
        if (!approved)
            for (auto& [name, text] : files)
                if (name != "Metadata/slicer-klein.json")
                    CHECK(text.find("KLEIN-") == std::string::npos);
        auto doc = open_project(path, {}, profiles);
        REQUIRE(doc.format == ProjectFormat::Native);
        check_project(doc.project, p);
        current = std::move(doc.project);
    }
    if (profiles) {
        check_project(open_project(path, {}).project, p);
        REQUIRE_THROWS_WITH(save_project(path, current, ProjectFormat::Presets, profiles),
                            ContainsSubstring("Review custom printer commands"));
        current.machine = "Unavailable printer";
        save_project(path, current, ProjectFormat::Native, profiles);
        auto settings = Json::parse(package_files(path).at("Metadata/project_settings.config"));
        CHECK_FALSE(settings.contains("machine_start_gcode"));
        check_project(open_project(path, {}, profiles).project, current);
    }
}
} // namespace

TEST_CASE("All project fields survive two saves without a profile", "[3mf]")
{
    project_round_trip(nullptr);
    Temp    temp;
    Project empty;
    empty.plates.push_back({"Also empty", {}, -1});
    save_project(temp.path / "empty.3mf", empty);
    check_project(open_project(temp.path / "empty.3mf", {}).project, empty);
}

TEST_CASE("All project fields survive two saves with installed profiles", "[installed][3mf]")
{
    Profiles profiles(vendor);
    project_round_trip(&profiles);
}

TEST_CASE("3MF components can reference a model later in the archive", "[3mf]")
{
    auto doc = open_project(fs::path(FIXTURE_DIR) / "assembly.3mf", {});
    REQUIRE(doc.project.plate().parts.size() == 1);
    auto& part = doc.project.plate().parts.front();
    CHECK(part.name == "Assembly");
    CHECK_FALSE(part.printable);
    REQUIRE(part.mesh->size() == 3);
    CHECK(part.mesh->at(0) == Vec(10, 24, 1));
    CHECK(part.mesh->at(1) == Vec(10, 20, 0));
    CHECK(part.mesh->at(2) == Vec(12, 20, 0));
    CHECK(part.facets.at(0)[1] == 1);
}

TEST_CASE("3MF import rejects malformed component models", "[3mf]")
{
    const fs::path fixtures = FIXTURE_DIR;
    CHECK_THROWS_WITH(open_project(fixtures / "doctype.3mf", {}), ContainsSubstring("3MF XML"));
    CHECK_THROWS_WITH(open_project(fixtures / "trailing.3mf", {}), ContainsSubstring("3MF XML"));
    CHECK_THROWS_WITH(open_project(fixtures / "bad-index.3mf", {}), ContainsSubstring("vertex index"));
    for (auto file : {"bad-coordinate.3mf", "hex-coordinate.3mf", "overflow-coordinate.3mf"})
        CHECK_THROWS_WITH(open_project(fixtures / file, {}), ContainsSubstring("vertex coordinate"));
}

TEST_CASE("A plate filled past its edges can be saved and reopened")
{
    Temp    temp;
    Project p;
    auto    part = sample_part();
    // Copies and Fill accepts up to 500 copies. Rows continue beyond the bed.
    p.plate().parts.assign(500, part);
    p.plate().arrange(Vec(260, 260, 260));
    float reach = 0;
    for (auto& copy : p.plate().parts)
        reach = std::max(reach, copy.position.cwiseAbs().maxCoeff());
    REQUIRE(reach > 1000);
    save_project(temp.path / "many.3mf", p);
    auto copy = open_project(temp.path / "many.3mf", {}).project;
    REQUIRE(copy.plate().parts.size() == 500);
    CHECK(copy.plate().parts.back().position == p.plate().parts.back().position);
}

TEST_CASE("Transforms that a project cannot store are rejected before an edit")
{
    auto part = sample_part();
    CHECK_NOTHROW(part.check_transform());
    auto invalid = [&](auto change) {
        auto copy = part;
        change(copy);
        CHECK_THROWS(copy.check_transform());
    };
    invalid([](Part& p) { p.position.x() = std::numeric_limits<float>::infinity(); });
    invalid([](Part& p) { p.position.y() = 2e6f; });
    invalid([](Part& p) { p.position.z() = -1; });
    invalid([](Part& p) { p.rotation.z() = 361; });
    invalid([](Part& p) { p.scale = 0; });
    invalid([](Part& p) { p.scale = 101; });
}

TEST_CASE("Model names from non-UTF-8 file names can be saved")
{
    Temp temp;
    auto source = temp.path / "Geh\xe4use.stl";
#ifdef __APPLE__
    // APFS rejects invalid UTF-8 on creation. Exercise the same conversion
    // used for model names before writing the fixture.
    source = temp.path / display_name(source.filename());
#endif
    write_stl(source, sample_part());
    Project p;
    p.plate().parts = import_models(source);
    CHECK(p.plate().parts.front().source == source);
    REQUIRE_NOTHROW(save_project(temp.path / "case.3mf", p));
    auto copy = open_project(temp.path / "case.3mf", {}).project;
    CHECK(copy.plate().parts.front().name == "Geh\xef\xbf\xbduse.stl");
}

TEST_CASE("Replacing a file is atomic and keeps its permissions")
{
    Temp    temp;
    auto    part = sample_part();
    Project p;
    p.plate().parts = {part};
    auto mode       = [](const fs::path& path) { return fs::status(path).permissions() & fs::perms::all; };
    auto shared     = fs::perms::owner_read | fs::perms::owner_write | fs::perms::group_read | fs::perms::group_write;
    auto project    = temp.path / "shared.3mf";
    save_project(project, p);
    fs::permissions(project, shared);
    save_project(project, p);
    CHECK(mode(project) == shared);

    // Stop partway through each writer. The previous export must survive intact.
    auto stl = temp.path / "model.stl";
    export_stl(stl, part);
    const auto       complete = fs::file_size(stl);
    std::atomic_bool cancel{true};
    CHECK_THROWS(export_stl(stl, part, &cancel));
    CHECK(fs::file_size(stl) == complete);
    CHECK(load_mesh(stl).mesh->size() == part.mesh->size());
    CHECK_THROWS(export_stl(temp.path / "missing" / "model.stl", part));

    std::vector<fs::path> files;
    for (auto& entry : fs::directory_iterator(temp.path))
        files.push_back(entry.path());
    CHECK(files.size() == 2); // No abandoned temporary files.
}

TEST_CASE("The installed CLI must return trustworthy toolpaths and warning status", "[.][engine]")
{
    Temp       temp;
    const auto contents = fs::path(FIXTURE_DIR) / "Test Slicer.app" / "Contents";
    REQUIRE(fs::equivalent(engine, contents / "MacOS/Test Engine"));
    REQUIRE(fs::equivalent(vendor, contents / "Resources/profiles/Anycubic"));
    Profiles profiles(vendor);
    auto     p      = profiles.defaults();
    p.plate().parts = {load_mesh(cube)};
    p.plate().parts.front().place(80, 50);
    std::vector<int> stages;
    auto             result = slice(profiles, p, engine, false, [&](int n, auto) { stages.push_back(n); });
    CHECK(stages == std::vector<int>{42, 100});
    CHECK(result.warning == "test warning");
    auto invoke = [&](const char* mode) {
        auto executable = temp.path / mode;
        fs::copy_file(engine, executable);
        return slice(profiles, p, executable, false);
    };
    for (auto mode : {"rejected", "failed", "corrupt", "incomplete", "missing-package", "mismatch", "duplicate", "wrong-nozzle"}) {
        INFO(mode);
        CHECK_THROWS(invoke(mode));
    }
#ifdef KLEIN_OPTIONAL_SLICE_REPORT
    auto missing = invoke("no-report");
    CHECK_FALSE(missing.warning.empty());
    CHECK(missing.gcode == result.gcode);
    export_package(temp.path / "export.3mf", missing);
    CHECK(read_package(temp.path / "export.3mf", 1, false).gcode == missing.gcode);
#else
    CHECK_THROWS(invoke("no-report"));
#endif
#ifdef KLEIN_NO_STEP
    std::ofstream(temp.path / "unsupported.STP") << "STEP";
    CHECK_THROWS_WITH(import_models(temp.path / "unsupported.STP"), ContainsSubstring("STEP import is unavailable"));
    CHECK_THROWS_WITH(import_models(fs::path(FIXTURE_DIR) / "mixed.zip"), ContainsSubstring("STEP import is unavailable"));
#endif
}

TEST_CASE("G-code numbers stop at axis letters, comments and line endings")
{
    auto result = parse_gcode("M83\r\n;Z:2e-1\r\n;WIDTH:.45\nG1 X1 Y2\nM104 S205; ignored\nG1 X-3.5Y4 F1.2e3 E.2;X1\nG1 Y0X10 E.2\n", false);
    REQUIRE(result.paths.size() == 2);
    CHECK(result.paths.back().end.y() == 0.f);
    CHECK(result.paths.back().end.x() == 10.f);
    auto& path = result.paths.front();
    CHECK(path.end.x() == -3.5f);
    CHECK(path.end.y() == 4.f);
    CHECK(path.speed == 20.f);
    CHECK(path.temperature == 205.f);
    CHECK(path.width == .45f);
    CHECK(result.layers.front().z == .2f);
}

TEST_CASE("Preview distinguishes travel, retraction, extrusion and arcs")
{
    auto result = parse_gcode("M83\n;Z:0.2\nG1 X1 Y2\nG1 X2 E-.1\nG1 X3 E.2\n;Z:0.4\nG3 X5 Y2 I1 J0 E1\n", false);
    REQUIRE(result.layers.size() == 2);
    REQUIRE(result.layers[0].end == 1);
    REQUIRE(result.paths.back().end.x() == 5);
    REQUIRE(result.paths.size() > 3);
    REQUIRE_THROWS(parse_gcode("G1 X0 Y1", false));
}

TEST_CASE("A catalog without the reference printer chooses only compatible installed defaults")
{
    Temp temp;
    for (auto directory : {"machine", "filament", "process"})
        fs::create_directory(temp.path / directory);
    std::ofstream(temp.path / "machine" / "base.json") << R"({
        "name":"Base", "printer_model":"Anycubic Example", "single_extruder_multi_material":"1",
        "printable_area":["0x0","250x0","250x230","0x230"], "printable_height":"290",
        "min_layer_height":["0.05"], "max_layer_height":["0.3"],
        "default_print_profile":"Standard @Missing", "default_filament_profile":["Missing"]
    })";
    std::ofstream(temp.path / "machine" / "small.json") << R"({
        "name":"Small", "inherits":"Base", "instantiation":"true", "nozzle_diameter":["0.2"],
        "change_filament_gcode":"; T[next_extruder]\nM600"
    })";
    std::ofstream(temp.path / "machine" / "standard.json") << R"({
        "name":"Standard", "inherits":"Base", "instantiation":"true", "nozzle_diameter":["0.4"],
        "change_filament_gcode":"T[next_extruder] ; change tool"
    })";
    std::ofstream(temp.path / "process" / "process.json") << R"({
        "name":"Normal", "compatible_printers":["Small","Standard"], "instantiation":"true"
    })";
    std::ofstream(temp.path / "filament" / "filament.json") << R"({
        "name":"Test PLA", "compatible_printers":["Small","Standard"], "instantiation":"true", "filament_type":["PLA"],
        "nozzle_temperature":["215"], "nozzle_temperature_range_low":["190"], "nozzle_temperature_range_high":["225"]
    })";
    // One damaged entry must not hide the remaining printers.
    std::ofstream(temp.path / "machine" / "damaged.json") << R"({
        "name":"Damaged", "instantiation":"true", "printable_area":["0x0","250x0","250x230","0x230"]
    })";
    Profiles profiles(temp.path);
    CHECK(profiles.machines().size() == 2);
    auto p = profiles.defaults();
    CHECK(p.machine == "Standard");
    CHECK(p.process == "Normal");
    CHECK(p.filament == "Test PLA");
    CHECK(profiles.machine(p).bed == Vec(250, 230, 290));
    CHECK_FALSE(profiles.machine(p).supports_lan_printing());
    CHECK(profiles.supports_slots(p));
    p.plate().overrides["nozzle_temperature"] = "212";
    profiles.validate(p);
    p.plate().overrides["nozzle_temperature"] = "226";
    CHECK_THROWS(profiles.validate(p));
    CHECK_THROWS(profiles.defaults("Missing"));
    CHECK_THROWS(profiles.defaults(""));
    auto small = profiles.defaults("Small");
    CHECK_FALSE(profiles.supports_slots(small));
    CHECK(profiles.compatible_slots(small).empty());
    small.plate().parts              = {sample_part()};
    small.plate().parts.front().slot = 2;
    CHECK_THROWS(profiles.validate(small));
    small.plate().parts.front().slot = 1;
    small.plate().changes            = {{1, 1}};
    CHECK_THROWS(profiles.validate(small));
    small.plate().changes = {{1, 0}};
    CHECK_NOTHROW(profiles.validate(small));
}

TEST_CASE("Every installed Anycubic nozzle slices with its own temperature and cooling controls", "[installed][catalog]")
{
    Profiles profiles(vendor);
    auto     model = load_mesh(cube);
    model.scale    = .3f;
    for (auto& file : fs::directory_iterator(vendor / "machine")) {
        if (file.path().extension() != ".json")
            continue;
        auto raw = nlohmann::json::parse(std::ifstream(file.path()));
        if (raw.value("instantiation", "") != "true")
            continue;
        INFO(file.path());
        auto  p      = profiles.defaults(raw.at("name"));
        auto& m      = profiles.machine(p);
        auto  fields = profiles.fields(p);
        auto  key    = [&](std::string base) {
            std::string match;
            for (auto& f : fields)
                if (f.key == base || f.key == base + "_BRASS" || f.key == base + "_HS") {
                    CHECK(match.empty());
                    match = f.key;
                }
            REQUIRE_FALSE(match.empty());
            return match;
        };
        p.overrides[key("nozzle_temperature_initial_layer")] = "215";
        p.plate().overrides[key("nozzle_temperature")]       = "210";
        p.overrides[key("fan_min_speed")]                    = "37";
        model.place(m.bed.x() / 2, m.bed.y() / 2);
        p.plate().parts = {model};
        auto output     = slice(profiles, p, engine, false);
        CHECK(output.machine == m.name);
        CHECK(output.gcode.find("; printer_model = " + m.model + "\n") != std::string::npos);
        CHECK(output.gcode.find("; nozzle_temperature_initial_layer = 215\n") != std::string::npos);
        CHECK(output.gcode.find("; nozzle_temperature = 210\n") != std::string::npos);
        CHECK(output.gcode.find("; fan_min_speed = 37\n") != std::string::npos);
        Temp temp;
        auto path = temp.path / "job.gcode.3mf";
        export_package(path, output);
        auto reopened = open_project(path, {}, &profiles);
        CHECK(reopened.format == ProjectFormat::Presets);
        CHECK(reopened.project.machine == m.name);
        if (m.supports_lan_printing()) {
            Lan::PrintRequest request;
            request.profile = {m.name, m.model, m.nozzle};
            request.paints  = Lan::slice_paints(output.gcode);
            request.gcode   = std::make_shared<const std::string>(std::move(output.gcode));
            CHECK_NOTHROW(Lan::validate_slice(request));
        }
    }
}

TEST_CASE("Installed automatic tool changes produce separate toolpaths", "[installed][catalog]")
{
    Profiles profiles(vendor);
    for (auto& [name, m] : profiles.machines()) {
        INFO(name);
        auto p = profiles.defaults(name);
        auto a = load_mesh(cube), b = load_mesh(cube);
        a.scale = b.scale = .35f;
        a.place(75, 90);
        b.place(150, 145);
        b.slot          = 2;
        p.plate().parts = {a, b};
        if (!profiles.supports_slots(p)) {
            CHECK_FALSE(m.supports_lan_printing());
            CHECK(profiles.compatible_slots(p).empty());
            CHECK_THROWS(profiles.validate(p));
            continue;
        }
        REQUIRE_FALSE(profiles.compatible_slots(p).empty());
        auto result = slice(profiles, p, engine, false);
        CHECK(std::any_of(result.paths.begin(), result.paths.end(),
                          [](auto& path) { return path.slot == 2 && path.feature == Feature::Wall && std::abs(path.end.x() - 150) < 4; }));
        CHECK(Lan::slice_paints(result.gcode).size() == 2);
    }
}

TEST_CASE("A smaller multicolor printer keeps compatible assignments and resets an out-of-bed tower", "[installed][catalog]")
{
    Profiles profiles(vendor);
    auto     large                   = profiles.defaults("Anycubic Kobra 3 Max 0.4 nozzle");
    large.plate().parts              = {sample_part()};
    large.plate().parts.front().slot = 2;
    large.plate().tower_y            = 350;
    profiles.validate(large);
    auto small   = profiles.defaults("Anycubic Kobra S1 0.4 nozzle");
    small.plates = large.plates;
    CHECK_THROWS(profiles.validate(small));
    CHECK_FALSE(profiles.adapt_settings(small, large).empty());
    CHECK(small.plate().parts.front().slot == 2);
    CHECK(small.plate().tower_y < profiles.machine(small).bed.y());
    profiles.validate(small);
}

TEST_CASE("Kobra 4 profiles and real engine output agree", "[installed]")
{
    Profiles profiles(vendor);
    for (auto nozzle : {"0.25", "0.4", "0.6", "0.8"}) {
        auto p = profiles.defaults("Anycubic Kobra 4 " + std::string(nozzle) + " nozzle");
        INFO(p.machine);
        REQUIRE(p.process.find(p.machine) != std::string::npos);
        REQUIRE(p.filament.find(p.machine) != std::string::npos);
        REQUIRE(profiles.machine(p).bed == Vec(260, 260, 260));
        const auto& assets = profiles.machine(p).assets;
        REQUIRE(assets.model == vendor / "Anycubic Kobra 4_buildplate_model.stl");
        REQUIRE(assets.texture == vendor / "Anycubic Kobra 4_buildplate_texture.svg");
        REQUIRE(fs::is_regular_file(assets.model));
        REQUIRE(fs::is_regular_file(assets.texture));
        p.plate().parts = {load_mesh(cube)};
        p.plate().parts.front().place(80, 50);
        p.overrides = {{"post_process", "invalid"}};
        REQUIRE_THROWS(profiles.validate(p));
        p.overrides = {{"sparse_infill_density", "31"}, {"wall_loops", "3"}};
        auto suffix = std::string(p.machine.find("0.25") != std::string::npos ? "_BRASS" : "_HS");
        p.overrides["nozzle_temperature_initial_layer" + suffix] = "215";
        p.overrides["nozzle_temperature" + suffix]               = "210";
        REQUIRE_THROWS(slice(profiles, p, engine, true));
        auto result = slice(profiles, p, engine, false);
        REQUIRE(result.paths.front().temperature == Approx(215));
        Lan::PrintRequest request;
        request.profile = {p.machine, profiles.machine(p).model, profiles.machine(p).nozzle};
        request.gcode   = std::make_shared<const std::string>(result.gcode);
        request.paints  = Lan::slice_paints(result.gcode);
        CHECK_NOTHROW(Lan::validate_slice(request));
        Temp temp;
        auto job = temp.path / "sliced.3mf";
        export_package(job, result);
        auto doc = open_project(job, {}, &profiles);
        REQUIRE(doc.format == ProjectFormat::Presets);
        REQUIRE(doc.project.machine == p.machine);
        REQUIRE(doc.project.overrides.at("wall_loops") == "3");
        REQUIRE(doc.project.plate().parts.size() == 1);
        REQUIRE(doc.project.plate().parts.front().position.isApprox(Vec(80, 50, 0)));
        REQUIRE(result.gcode.find("CENTER=80,50") != std::string::npos);
        REQUIRE(result.gcode.find("printer_settings_id = " + p.machine) != std::string::npos);
        REQUIRE(result.gcode.find("print_settings_id = " + p.process) != std::string::npos);
        REQUIRE(result.gcode.find(p.filament) != std::string::npos);
        REQUIRE(result.gcode.find("sparse_infill_density = 31%") != std::string::npos);
        REQUIRE(result.gcode.find("extruderTemp=215") != std::string::npos);
        REQUIRE(result.gcode.find("; nozzle_temperature = 210\n") != std::string::npos);
        REQUIRE(result.gcode.find("wall_loops = 3") != std::string::npos);
        REQUIRE_FALSE(result.duration.empty());
        REQUIRE_FALSE(result.grams.empty());
        REQUIRE(result.layers.size() > 30);
    }
}

TEST_CASE("Invalid files, oversized settings and empty exports fail before writing")
{
    Temp temp;
    auto bad = temp.path / "bad.obj";
    std::ofstream(bad) << "v 1 1 1\nf 1 2 3\n";
    REQUIRE_THROWS(load_mesh(bad));
    REQUIRE_THROWS(open_project(bad, {}));
    REQUIRE_THROWS(export_gcode(temp.path / "empty.gcode", {}));
    REQUIRE_FALSE(fs::exists(temp.path / "empty.gcode"));
    Field count{"Test", "count", "Count", "", 0, 10, 1};
    REQUIRE_FALSE(count.accepts("nan"));
    REQUIRE_FALSE(count.accepts("0.5"));
    REQUIRE_FALSE(count.accepts("11"));
    REQUIRE_FALSE(count.accepts("1 mm"));
    REQUIRE(count.accepts("7"));
}

TEST_CASE("A stack of independent models keeps its height through 3MF and slicing", "[installed][placement]")
{
    Profiles profiles(vendor);
    auto     p    = profiles.defaults();
    auto     base = load_mesh(cube), top = base;
    base.place(130, 130);
    top.scale       = .5f;
    top.position    = Vec(133, 130, 20);
    p.plate().parts = {top, base};
    Temp temp;
    save_project(temp.path / "export.3mf", p, ProjectFormat::Presets, &profiles);
    auto exported = open_project(temp.path / "export.3mf", {}, &profiles);
    REQUIRE(exported.format == ProjectFormat::Presets);
    REQUIRE(exported.project.plate().parts.size() == 1);
    save_project(temp.path / "stack.3mf", p, ProjectFormat::Native, &profiles);
    auto copy = open_project(temp.path / "stack.3mf", {}).project;
    REQUIRE(copy.plate().parts.size() == 2);
    REQUIRE(copy.plate().parts.front().position == top.position);
    REQUIRE(copy.plate().issue(profiles.machine(copy).bed).empty());
    auto result = slice(profiles, copy, engine, false);
    REQUIRE(result.layers.back().z == Approx(30));
    auto upper_wall = [](const Path& path) {
        return path.feature == Feature::Wall && path.end.z() > 25 && path.end.y() > 124 && path.end.y() < 136;
    };
    REQUIRE(std::any_of(result.paths.begin(), result.paths.end(),
                        [&](auto& path) { return upper_wall(path) && path.end.x() > 137 && path.end.x() < 138; }));
    REQUIRE(copy.plate().parts.size() == 2);
    copy.plate().parts.front().slot = 2;
    auto colored                    = slice(profiles, copy, engine, false);
    REQUIRE(std::any_of(colored.paths.begin(), colored.paths.end(), [&](auto& path) { return upper_wall(path) && path.slot == 2; }));
    copy.plate().parts.front().position.z() -= 1;
    REQUIRE_THROWS_WITH(slice(profiles, copy, engine, false), ContainsSubstring("intersect"));
}

TEST_CASE("Distinct slots, placement and settings survive reopening and slicing", "[installed]")
{
    Profiles profiles(vendor);
    Project  p = profiles.defaults();
    auto     a = load_mesh(cube), b = a;
    a.place(75, 90);
    b.place(150, 145);
    b.slot          = 2;
    p.plate().parts = {a, b};
    Temp temp;
    profiles.save_setup(p, temp.path / "config" / "defaults.json");
    auto fresh = profiles.load_setup(temp.path / "config" / "defaults.json");
    REQUIRE(fresh.plate().parts.empty());
    REQUIRE(fresh.filament == p.filament);
    save_project(temp.path / "two.3mf", p);
    auto doc = open_project(temp.path / "two.3mf", {});
    REQUIRE(doc.format == ProjectFormat::Native);
    auto& copy = doc.project;
    REQUIRE(copy.plate().slots() == 2);
    auto result = slice(profiles, copy, engine, false);
    REQUIRE(result.gcode.find("CENTER=75,90") != std::string::npos);
    REQUIRE(result.gcode.find("CENTER=150,145") != std::string::npos);
    REQUIRE(result.gcode.find("\nT1\n") != std::string::npos);
    REQUIRE(result.gcode.find(";TYPE:Prime tower") != std::string::npos);
    REQUIRE(result.paths.front().width > 0);
    REQUIRE(result.paths.front().height > 0);
    copy.machine = "Missing printer";
    REQUIRE_THROWS(profiles.validate(copy));
}

TEST_CASE("External project metadata can only set recognized profile controls", "[installed]")
{
    Profiles profiles(vendor);
    Project  p = profiles.defaults();
    REQUIRE(profiles.import_settings(p, R"json({
        "printer_settings_id":"Anycubic Kobra 4 0.4 nozzle",
        "filament_settings_id":["Anycubic PLA @Anycubic Kobra 4 0.4 nozzle"],
        "print_settings_id":"0.20mm Standard @Anycubic Kobra 4 0.4 nozzle",
        "nozzle_diameter":["0.4"],
        "wall_loops":"4",
        "sparse_infill_density":"27%",
        "post_process":"external",
        "machine_start_gcode":"external",
        "outer_wall_speed":"-2"
    })json"));
    REQUIRE(p.overrides.size() == 2);
    REQUIRE(p.overrides.at("sparse_infill_density") == "27");
    REQUIRE(p.overrides.at("wall_loops") == "4");
    REQUIRE_FALSE(profiles.import_settings(p, R"({"printer_settings_id":"unknown"})"));
    REQUIRE(p.overrides.at("wall_loops") == "4");
}

#include "application/Design.hpp"

TEST_CASE("Solid tools preserve physical dimensions and winding")
{
    auto box    = primitive(Shape::Box, 20, 20);
    auto report = analyze(box);
    REQUIRE(report.open_edges == 0);
    REQUIRE(report.volume == Approx(8000));
    auto mirrored = resize_model(box, {-1, 2, 1});
    REQUIRE(mirrored.bounds().sizes().isApprox(Vec(20, 40, 20)));
    REQUIRE(analyze(mirrored).volume == Approx(16000));
    auto halves = cut(box, 2, 10, 2);
    REQUIRE(halves.size() == 2);
    REQUIRE(analyze(halves[0]).open_edges == 0);
    REQUIRE(halves[0].bounds().sizes().z() > 11);
    auto second = box;
    second.place(20, 10);
    REQUIRE(analyze(combine({box, second}, Boolean::Union)).volume == Approx(12000));
    REQUIRE(analyze(combine({box, second}, Boolean::Subtract)).volume == Approx(4000));
    REQUIRE(analyze(combine({box, second}, Boolean::Intersect)).volume == Approx(4000));
    second.place(60, 40);
    REQUIRE(split_shells(merged_mesh({box, second})).size() == 2);
    REQUIRE_THROWS(cut(box, 0, 20));
    REQUIRE_THROWS(resize_model(box, Vec::Zero()));
    REQUIRE(orient(mirrored).bounds().sizes().z() == Approx(20));
    REQUIRE(analyze(lettering("O", 12, 2)).open_edges == 0);
    REQUIRE_THROWS(lettering("", 12, 2));
    REQUIRE(simplify(primitive(Shape::Sphere, 20, 20), 1).mesh->size() < primitive(Shape::Sphere, 20, 20).mesh->size());
}

TEST_CASE("Paint strokes, connected regions, gap repair and channel erasure")
{
    auto box = primitive(Shape::Box, 10, 10);
    paint_surface(box, {{0, Vec::Zero()}, {1, Vec::Zero()}}, 0, 8, 2);
    REQUIRE(box.facets.size() == 2);
    REQUIRE(box.facets.at(1)[0] == 2);
    paint_surface(box, {{2, Vec::Zero()}}, 4, 1, 1);
    REQUIRE(box.facets.size() == 12);
    REQUIRE(box.facets.at(0)[1] == 1);
    paint_surface(box, {{0, Vec::Zero()}}, 0, 0, 1);
    REQUIRE(box.facets.size() == 11);
    paint_surface(box, {{0, Vec::Zero()}}, 5, 1, 10);
    REQUIRE(box.facets.at(0)[1] == 1);
    REQUIRE_THROWS(paint_surface(box, {{20, Vec::Zero()}}, 0, 1, 1));
}

TEST_CASE("New geometry imports check dimensions and reject external XML")
{
    Temp temp;
    auto svg = temp.path / "shape.svg";
    std::ofstream(svg)
        << R"(<svg xmlns="http://www.w3.org/2000/svg" width="12mm" height="8mm" viewBox="0 0 12 8"><rect width="12" height="8"/></svg>)";
    REQUIRE(import_models(svg).front().bounds().sizes().isApprox(Vec(12, 8, 2), 1e-4));
    auto amf = temp.path / "one.amf";
    std::ofstream(amf) << R"(<amf unit="inch"><object id="0"><mesh><vertices>
<vertex><coordinates><x>0</x><y>0</y><z>0</z></coordinates></vertex>
<vertex><coordinates><x>1</x><y>0</y><z>0</z></coordinates></vertex>
<vertex><coordinates><x>0</x><y>1</y><z>0</z></coordinates></vertex></vertices>
<volume><triangle><v1>0</v1><v2>1</v2><v3>2</v3></triangle></volume></mesh></object></amf>)";
    REQUIRE(import_models(amf).front().bounds().sizes().x() == Approx(25.4));
    std::ofstream(amf) << R"(<!DOCTYPE amf SYSTEM "invalid"><amf/>)";
    REQUIRE_THROWS(import_models(amf));
    auto zip = temp.path / "bad.zip";
    std::ofstream(zip) << "not an archive";
    REQUIRE_THROWS(import_models(zip));
}

TEST_CASE("Selection toggles and overflow are stable through a native project")
{
    Temp    temp;
    Project p;
    auto&   pl = p.plate();
    pl.parts.assign(5, primitive(Shape::Box, 15, 12));
    pl.choose(0);
    pl.choose(2, true);
    pl.choose(4, true);
    REQUIRE(pl.chosen().size() == 3);
    pl.choose(2, true);
    REQUIRE(pl.chosen().size() == 2);
    p.distribute({34, 34, 40}, 3, false);
    REQUIRE(p.plates.size() == 2);
    p.colors[8]                           = "#FEDCBA";
    p.materials[8]                        = "test";
    p.plate().locked                      = true;
    p.plate().changes[1.2]                = 0;
    p.plate().overrides["print_sequence"] = "by object";
    auto& part                            = p.plate().parts.front();
    part.slot                             = 8;
    part.printable                        = false;
    part.ranges                           = {{1, 2, {{"layer_height", "0.1"}}}};
    part.overrides                        = {{"wall_loops", "4"}};
    part.facets[3]                        = {8, 1, 2, 1};
    save_project(temp.path / "native.3mf", p);
    auto restored = open_project(temp.path / "native.3mf", {}).project;
    REQUIRE(restored.colors == p.colors);
    REQUIRE(restored.materials == p.materials);
    REQUIRE(restored.plate().locked);
    REQUIRE(restored.plate().changes == p.plate().changes);
    REQUIRE(restored.plate().overrides == p.plate().overrides);
    auto& restored_part = restored.plate().parts.front();
    REQUIRE_FALSE(restored_part.printable);
    REQUIRE(restored_part.facets == part.facets);
    REQUIRE(restored_part.overrides == part.overrides);
    REQUIRE(restored_part.ranges.at(0).settings == part.ranges.at(0).settings);
    save_project(temp.path / "generic.3mf", p, ProjectFormat::Geometry);
    REQUIRE(open_project(temp.path / "generic.3mf", {}).format == ProjectFormat::Geometry);
}

TEST_CASE("Trace plain G-code and export actual line segments")
{
    auto r = parse_gcode("M83\nT2\nM104 S210\nM106 S255\nG1 X1 Y2 Z0.2\nG1 X5 F1200 E1\nG1 E-1\nG1 X3\nG1 E1\nG1 Z0.4\nG1 X4 E.1\n", false);
    REQUIRE(r.paths.size() == 2);
    REQUIRE(r.layers.size() == 2);
    REQUIRE(r.events.size() == 3);
    REQUIRE(r.paths.front().speed == Approx(20));
    REQUIRE(r.paths.front().temperature == 210);
    REQUIRE(r.paths.front().fan == 100);
    REQUIRE(r.paths.front().slot == 3);
    REQUIRE(r.gcode.substr(r.paths.front().offset, 5) == "G1 X5");
    Temp temp;
    export_paths(temp.path / "out.obj", r);
    REQUIRE(fs::file_size(temp.path / "out.obj") > 20);
}

TEST_CASE("Object and height settings reach the installed engine", "[installed]")
{
    Profiles profiles(vendor);
    auto     p = profiles.defaults();
    auto     a = load_mesh(cube);
    a.place(80, 50);
    auto hidden      = a;
    hidden.printable = false;
    hidden.place(180, 150);
    a.overrides["wall_loops"] = "6";
    a.ranges                  = {{5, 15, {{"layer_height", "0.1"}}}};
    p.plate().parts           = {a, hidden};
    p.plate().changes[3]      = 0;
    p.overrides = {{"ironing_flow", "12"}, {"filament_z_hop", "0.6"}, {"filament_retraction_speed", "35"}, {"textured_plate_temp", "55"}};
    std::vector<int> stages;
    auto             r = slice(profiles, p, engine, false, [&](int n, auto) { stages.push_back(n); });
    REQUIRE(r.layers.size() == 150);
    REQUIRE(r.gcode.find("CENTER=80,50") != std::string::npos);
    REQUIRE(r.gcode.find("CENTER=180,150") == std::string::npos);
    REQUIRE(r.gcode.find(";PAUSE_PRINT") != std::string::npos);
    REQUIRE(r.gcode.find("ironing_flow = 12%") != std::string::npos);
    REQUIRE(r.gcode.find("textured_plate_temp = 55") != std::string::npos);
    REQUIRE(r.gcode.find("filament_z_hop = 0.6") != std::string::npos);
    REQUIRE(stages.size() > 1);
    Temp temp;
    export_package(temp.path / "out.3mf", r);
    REQUIRE(package_plates(temp.path / "out.3mf") == std::vector<unsigned>{1});
    REQUIRE(read_package(temp.path / "out.3mf", 1, false).gcode == r.gcode);
    REQUIRE_THROWS(read_package(temp.path / "out.3mf", 2, false));
    p.plate().parts[0].overrides["machine_start_gcode"] = "invalid";
    REQUIRE_THROWS(profiles.validate(p));
}

TEST_CASE("Paint and PLA slot settings survive 3MF and reach G-code", "[installed]")
{
    Profiles profiles(vendor);
    auto     p = profiles.defaults();
    auto     a = primitive(Shape::Box, 20, 5);
    a.place(80, 50);
    for (size_t i = 0; i < 6; i++)
        a.facets[i] = {2, 0, 0, 0};
    p.plate().parts        = {a};
    p.colors[1]            = "#55CC44";
    p.colors[2]            = "#CC4455";
    p.materials[2]         = "Anycubic PLA High Speed @" + p.machine;
    p.plate().first_order  = {2, 1};
    p.plate().layer_orders = {{3, 16, {1, 2}}, {17, 24, {2, 1}}};
    p.plate().locked       = true;
    p.plate().overrides    = {{"print_sequence", "by layer"}, {"spiral_mode", "0"}};
    Temp temp;
    save_project(temp.path / "editable.3mf", p, ProjectFormat::Presets, &profiles);
    auto doc = open_project(temp.path / "editable.3mf", {}, &profiles);
    REQUIRE(doc.project.plate().parts.front().facets == a.facets);
    REQUIRE(doc.project.materials == p.materials);
    REQUIRE(doc.project.plate().locked);
    REQUIRE(doc.project.plate().first_order == p.plate().first_order);
    REQUIRE(doc.project.plate().layer_orders == p.plate().layer_orders);
    save_project(temp.path / "native-orders.3mf", p);
    auto restored = open_project(temp.path / "native-orders.3mf", {}, &profiles).project;
    REQUIRE(restored.plate().layer_orders == p.plate().layer_orders);
    restored.plate().layer_orders.back().from = 15;
    REQUIRE_THROWS(profiles.validate(restored));
    restored.plate().layer_orders.back() = {18, 24, {2, 2}};
    REQUIRE_THROWS(profiles.validate(restored));
    REQUIRE(doc.project.plate().overrides == p.plate().overrides);
    auto r = slice(profiles, p, engine, false);
    REQUIRE(r.gcode.find("filament_colour = #55CC44;#CC4455") != std::string::npos);
    REQUIRE(r.gcode.find("\nT1\n") != std::string::npos);
    REQUIRE(r.gcode.find("Anycubic PLA High Speed") != std::string::npos);
    REQUIRE(r.gcode.find(";TYPE:Prime tower") != std::string::npos);
    REQUIRE(r.filament_mm.at(1)[2] + r.filament_mm.at(2)[2] > 0);
}

TEST_CASE("A height switch produces a real tool change with tower parameters", "[installed]")
{
    Profiles profiles(vendor);
    auto     p    = profiles.defaults();
    auto     part = primitive(Shape::Box, 20, 6);
    part.place(80, 50);
    p.plate().parts      = {part};
    p.plate().changes[3] = 2;
    p.plate().purge      = {{1, 310}, {8, 300}};
    p.plate().tower_x    = 20;
    p.plate().tower_y    = 210;
    auto r               = slice(profiles, p, engine, false);
    REQUIRE(r.gcode.find("flush_volumes_matrix = 0,310,300,0") != std::string::npos);
    REQUIRE(r.gcode.find("wipe_tower_x = 20.000") != std::string::npos);
    REQUIRE(r.gcode.find("\nT1\n") != std::string::npos);
    REQUIRE(r.changes == "1");
    p.plate().changes.clear();
    auto b = part;
    b.place(140, 90);
    b.slot = 8;
    p.plate().parts.push_back(b);
    auto eight = slice(profiles, p, engine, false);
    REQUIRE(eight.gcode.find("\nT7\n") != std::string::npos);
}

TEST_CASE("Variable thickness and reviewed layer commands", "[installed]")
{
    Profiles profiles(vendor);
    auto     p    = profiles.defaults();
    auto     part = primitive(Shape::Box, 20, 20);
    part.place(80, 50);
    auto curve = adaptive_layers(primitive(Shape::Sphere, 20, 20), .1, .2, 2);
    REQUIRE(curve.front().second < curve.at(curve.size() / 2).second);
    part.curve                       = {{0, .2}, {.5, .1}, {1, .2}};
    p.plate().parts                  = {part};
    p.plate().custom[3]              = "; GNOME-CHECK";
    p.commands["layer_change_gcode"] = "; GNOME-LAYER";
    Temp temp;
    p.commands_approved = true;
    save_project(temp.path / "custom.3mf", p);
    p = open_project(temp.path / "custom.3mf", {}).project;
    REQUIRE_FALSE(p.commands_approved);
    REQUIRE(p.plate().parts.front().curve == part.curve);
    REQUIRE_THROWS(slice(profiles, p, engine, false));
    p.commands_approved = true;
    auto r              = slice(profiles, p, engine, false);
    REQUIRE(r.gcode.find("; GNOME-CHECK") != std::string::npos);
    REQUIRE(r.gcode.find("\n; GNOME-LAYER\n") != std::string::npos);
    REQUIRE(r.layers.size() > 110);
}

TEST_CASE("Multipart roles, plate placement and local heights survive interchange", "[installed]")
{
    Profiles profiles(vendor);
    Project  p   = profiles.defaults();
    auto     box = primitive(Shape::Box, 24, 10);
    box.place(80, 100);
    auto hole = primitive(Shape::Box, 10, 10);
    hole.place(80, 100);
    auto model            = assemble({box, hole});
    model.volumes[1].role = Role::Negative;
    model.name            = "Part & base";
    model.ranges          = {{2, 8, {{"layer_height", "0.1"}}}};
    p.plate().parts       = {model};
    auto second           = box;
    second.curve          = {{0, .2}, {.5, .1}, {1, .2}};
    p.plates.push_back({"Other", {second}, 0});
    Temp temp;
    for (bool native : {true, false}) {
        auto path = temp.path / "assembly.3mf";
        save_project(path, p, native ? ProjectFormat::Native : ProjectFormat::Presets, &profiles);
        auto  doc     = open_project(path, {}, &profiles);
        auto& project = doc.project;
        profiles.validate(project);
        REQUIRE(project.plates.size() == 2);
        REQUIRE(project.plates[1].parts.at(0).position.isApprox(second.position));
        REQUIRE(project.plates[1].parts.at(0).curve == second.curve);
        auto& restored = project.plate().parts.at(0);
        REQUIRE(restored.name == model.name);
        REQUIRE(restored.volumes.size() == 2);
        REQUIRE(restored.volumes[1].role == Role::Negative);
        REQUIRE(restored.ranges.at(0).settings.at("layer_height") == "0.1");
        translate_volume(restored, 1, {2, 0, 1});
        auto parts = separate(restored);
        REQUIRE(parts[1].position.x() == Approx(82));
        REQUIRE_FALSE(parts[1].printable);
    }
    REQUIRE_THROWS(save_project(temp.path / "generic.3mf", p, ProjectFormat::Geometry));
    auto r = slice(profiles, p, engine, false);
    REQUIRE(r.layers.size() == 80);
    // All extrusion endpoints in the middle layers should avoid the central hole.
    for (auto& path : r.paths)
        if (path.end.z() > 2 && path.end.z() < 8 && std::abs(path.end.x() - 80) < 4.9 && std::abs(path.end.y() - 100) < 4.9)
            FAIL("Negative volume became printable");
    p.plate().parts[0].overrides["filament_flow_ratio"] = "1";
    REQUIRE_THROWS(profiles.validate(p));
}

TEST_CASE("Calibration overrides and normal-mode motion limits reach the job", "[installed]")
{
    Profiles profiles(vendor);
    Project  p   = profiles.defaults();
    auto     box = primitive(Shape::Box, 25, 5);
    box.place(130, 130);
    p.plate().parts                    = {box};
    p.overrides["machine_max_speed_x"] = "490";
    p.plate().overrides                = {{"filament_flow_ratio", "1.04"},
                                          {"outer_wall_speed", "80"},
                                          {"enable_pressure_advance", "1"},
                                          {"pressure_advance", "0.042"}};
    auto r                             = slice(profiles, p, engine, false);
    REQUIRE(r.gcode.find("M203 X490 ") != std::string::npos);
    REQUIRE(r.gcode.find("filament_flow_ratio = 1.04") != std::string::npos);
    REQUIRE(r.gcode.find("outer_wall_speed = 80") != std::string::npos);
    REQUIRE(r.gcode.find("M900 K0.042") != std::string::npos);
    p.overrides["machine_max_speed_x"] = "10000";
    REQUIRE_THROWS(profiles.validate(p));
}

TEST_CASE("Vendor calibration models can be trimmed into test specimens", "[installed]")
{
    auto folder = vendor.parent_path().parent_path() / "calib";
    for (auto [file, z] : std::initializer_list<std::pair<const char*, float>>{{"temperature_tower/temperature_tower.stl", 270.001f},
                                                                               {"pressure_advance/tower_with_seam.stl", 12.f},
                                                                               {"vfa/VFA.stl", 10.01f},
                                                                               {"retraction/retraction_tower.stl", 15.4f}}) {
        DYNAMIC_SECTION(file)
        {
            auto part = cut(load_mesh(folder / file), 2, z)[0];
            REQUIRE(part.bounds().sizes().z() == Approx(z).margin(.01));
            if (z > 200)
                REQUIRE(cut(part, 2, z - 10)[1].bounds().sizes().z() == Approx(10).margin(.01));
        }
    }
}

TEST_CASE("Post-processing has a separate, validated output and a safe export stem")
{
    auto r    = parse_gcode("M83\nG1 X1 Y2 Z0.2\nG1 X5 F1200 E1\n", false);
    auto copy = post_process(r, "/usr/bin/true");
    REQUIRE(copy.gcode == r.gcode);
    REQUIRE_FALSE(copy.package);
    REQUIRE_THROWS(post_process(r, "/usr/bin/false"));
    REQUIRE_THROWS(post_process(r, "relative/path"));
    Project p;
    p.plate().name = "../one";
    REQUIRE(export_stem(p, "model", "{project}-{number}-{plate}") == "model-1-..-one");
    REQUIRE_THROWS(export_stem(p, "model", "{unknown}"));
    REQUIRE_THROWS(export_stem(p, "model", "../{number}"));
}

TEST_CASE("Post-processing stops a script and its children at the deadline", "[engine]")
{
    Temp temp;
    auto program = temp.path / "slow tool";
    std::ofstream(program) << "#!/bin/sh\ntrap '' TERM\n(sleep 6 && touch \"$0.survived\") &\nwait\n";
    fs::permissions(program, fs::perms::owner_all);
    auto r = parse_gcode("M83\nG1 X1 Y2 Z0.2\nG1 X5 F1200 E1\n", false);
    REQUIRE_THROWS_WITH(post_process(r, program, std::chrono::milliseconds(300)), "The post-processing program timed out.");
    std::this_thread::sleep_for(std::chrono::seconds(1));
    REQUIRE_FALSE(fs::exists(program.string() + ".survived"));
}

TEST_CASE("Archive paths stay private and external jobs can start at any plate")
{
    auto models = import_models(fs::path(FIXTURE_DIR) / "shapes.zip");
    REQUIRE(models.size() == 2);
    REQUIRE(models[0].name == "cube.obj");
    REQUIRE(models[0].source.empty());
    REQUIRE(models[1].name == "one.stl");
    auto package = fs::path(FIXTURE_DIR) / "saved.3mf";
    REQUIRE(package_plates(package) == (std::vector<unsigned>{2, 4}));
    REQUIRE(read_package(package, 4, false).paths.at(0).end.x() == 4);
}

TEST_CASE("Cache keys include every plate and model setting but ignore selection")
{
    Project p;
    p.plate().parts = {load_mesh(cube)};
    p.plates.push_back(p.plate());
    auto q = p;
    q.plate().choose(0);
    q.plate().locked = true;
    REQUIRE(q.same_slice(p, 0));
    SECTION("scale") { q.plate().parts[0].scale = 2; }
    SECTION("volume") { q.plate().parts[0].volumes = {{"body", 12}}; }
    SECTION("height range") { q.plate().parts[0].ranges.push_back({2, 3, {{"wall_loops", "2"}}}); }
    SECTION("paint") { q.plate().parts[0].facets[1] = {2, 0, 0, 0}; }
    SECTION("layer actions") { q.plate().changes[4] = 0; }
    SECTION("tower") { q.plate().tower_x += 1; }
    SECTION("settings") { q.plate().overrides["spiral_mode"] = "1"; }
    REQUIRE_FALSE(q.same_slice(p, 0));
    REQUIRE(q.same_slice(p, 1));
    q.colors[2] = "#ff7700";
    REQUIRE_FALSE(q.same_slice(p, 1));
}

TEST_CASE("A new material drops incompatible assignments only after review", "[installed]")
{
    Profiles catalog(vendor);
    auto     p            = catalog.defaults();
    auto     part         = load_mesh(cube);
    part.slot             = 3;
    part.facets[0]        = {3, 1, 0, 0};
    part.overrides        = {{"wall_loops", "4"}, {"flush_into_objects", "1"}};
    part.curve            = {{0, .1}, {1, .1}};
    p.plate().parts       = {part};
    p.plate().changes     = {{2, 0}, {4, 3}};
    p.plate().overrides   = {{"filament_flow_ratio", "1.02"}};
    p.plate().first_order = {3, 2, 1};
    catalog.validate(p);
    auto next     = p;
    next.filament = "Anycubic PETG @" + p.machine;
    REQUIRE_THROWS(catalog.validate(next));
    REQUIRE_FALSE(catalog.adapt_settings(next, p).empty());
    catalog.validate(next);
    REQUIRE(next.plate().parts[0].slot == 1);
    REQUIRE(next.plate().parts[0].facets.at(0) == Paint{0, 1, 0, 0});
    REQUIRE(next.plate().parts[0].overrides == Properties{{"wall_loops", "4"}});
    REQUIRE(next.plate().changes.size() == 1);
    REQUIRE(next.plate().overrides.empty());
    REQUIRE(p.plate().parts[0].slot == 3);
    auto wide   = catalog.defaults("Anycubic Kobra 4 0.8 nozzle");
    wide.plates = p.plates;
    REQUIRE_FALSE(catalog.adapt_settings(wide, p).empty());
    REQUIRE(wide.plate().parts[0].curve.empty());
    catalog.validate(wide);
}

TEST_CASE("Subdivision preserves closed volume, face marks and assembly boundaries")
{
    auto body  = primitive(Shape::Box, 20, 20);
    auto other = body;
    other.place(50, 50);
    auto assembly       = assemble({body, other});
    assembly.facets[15] = {4, 2, 1, 1};
    auto next           = refine_mesh(assembly, 2);
    REQUIRE(next.mesh->size() == 16 * assembly.mesh->size());
    REQUIRE(next.volumes[1].triangles == 16 * assembly.volumes[1].triangles);
    REQUIRE(next.facets.size() == 16);
    REQUIRE(next.facets.at(15 * 16 + 15) == assembly.facets.at(15));
    auto report = analyze(next);
    REQUIRE(report.open_edges == 0);
    REQUIRE(report.nonmanifold == 0);
    REQUIRE(report.volume == Approx(analyze(assembly).volume));
    REQUIRE_THROWS(refine_mesh(assembly, 7));
    REQUIRE_THROWS(clean_mesh(assembly));
    auto damaged = std::make_shared<Mesh>(*body.mesh);
    damaged->insert(damaged->end(), body.mesh->begin(), body.mesh->begin() + 3);
    damaged->insert(damaged->begin(), 3, Vec(0, 0, 0));
    body.mesh      = damaged;
    body.facets[1] = {2, 1, 0, 0};
    auto fixed     = clean_mesh(body);
    REQUIRE(fixed.facets.at(0) == body.facets.at(1));
    REQUIRE(fixed.mesh->size() == 36);
    REQUIRE(analyze(fixed).degenerate == 0);
    REQUIRE(analyze(fixed).nonmanifold == 0);
}

TEST_CASE("The starter key tag keeps its open hole and raised text through 3MF and real slicing", "[installed][design]")
{
    Profiles profiles(vendor);
    Project  p   = profiles.defaults();
    auto     tag = sample_part();
    REQUIRE(tag.bounds().sizes().isApprox(Vec(60, 18, 3)));
    REQUIRE(has_flat_base(tag));
    REQUIRE(analyze(tag).volume == Approx(3 * (42 * 18 + M_PI * (9 * 9 - 2.5 * 2.5))).epsilon(.001));
    tag.place(130, 130);
    auto label      = apply_tool(tag, lettering("K4", 8, 1), {Relief::Raise, face_plane(tag, Side::Top), 5});
    p.plate().parts = {label};
    Temp temp;
    save_project(temp.path / "tag.3mf", p);
    auto saved = open_project(temp.path / "tag.3mf", {}).project;
    REQUIRE(saved.plate().parts.front().bounds().sizes().isApprox(Vec(60, 18, 4)));
    auto result = slice(profiles, saved, engine, false);
    REQUIRE(result.layers.back().z == Approx(4));
    bool raised = false, rim = false;
    for (auto& path : result.paths) {
        if (path.end.z() > 3.01 && std::abs(path.end.x() - 135) < 9)
            raised = true;
        if (path.end.z() > .5 && path.end.z() < 2.9) {
            float radius = std::hypot(path.end.x() - 109, path.end.y() - 130);
            if (radius < 2.35)
                FAIL("The slicer filled the key ring hole");
            if (radius < 3)
                rim = true;
        }
    }
    REQUIRE(raised);
    REQUIRE(rim);
}
