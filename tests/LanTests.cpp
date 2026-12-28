// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#ifdef KLEIN_CATCH2_V3
#include <catch2/catch_test_macros.hpp>
#else
#include <catch2/catch.hpp>
#endif
#include "application/lan/Protocol.hpp"

using namespace SlicerKlein::App::Lan;

namespace {
const Connection printer{"192.168.10.42", "Kobra 4", "20028", "private serial", "private id", "private user", "private password"};
const Json       paint = {{"paint_index", 0}, {"material_type", "PLA"}, {"paint_color", {255, 0, 3}}};
const Json       info  = {{"state", "free"},
                          {"model", "Anycubic Kobra 4"},
                          {"printerName", "  Studio\n printer  "},
                          {"project", nullptr},
                          {"urls", {{"rtspUrl", "http://192.168.10.42:18088/flv?secret"}, {"fileUploadurl", "secret"}}},
                          {"temp", {{"curr_hotbed_temp", 60}, {"curr_nozzle_temp", 210}}}};
State            idle()
{
    State state(printer, "certificate");
    state.apply("info", {{"data", info}});
    state.apply("multiColorBox", Json::parse(R"({"action":"getInfo","data":{"multi_color_box":[{"id":0,"slots":[
        {"index":0,"type":"PLA","color":[125,22,33]},{"index":1,"type":"PETG","color":[17,44,80]},
        {"index":2,"type":"PLA","color":[255,0,3]},{"index":3,"type":"PLA","color":[255,0,3],"edit_status":2}]}]}})"));
    return state;
}
PrintRequest command(const State& state)
{
    auto report = state.report();
    return {report.device, {"Anycubic Kobra 4 0.4 nozzle", "Anycubic Kobra 4", "0.4"}, {}, {{0, "PLA", "#FF0003"}}, {report.slots.back()}};
}
} // namespace

TEST_CASE("LAN discovery only follows the private IPv4 sender", "[lan]")
{
    CHECK(addresses("10.0.0.1,172.16.0.1 192.168.1.1 10.0.0.1").size() == 3);
    for (auto invalid : {"", "host", "127.0.0.1", "169.254.169.254", "8.8.8.8", "192.168.1.2:42", "172.32.0.1", "::1"})
        CHECK_THROWS_AS(addresses(invalid), Problem);
    CHECK_FALSE(private_ip(std::string("10.0.0.1\0.example", 17)));
    std::string input;
    for (int i = 1; i <= 17; ++i)
        input += "10.0.0." + std::to_string(i) + " ";
    CHECK_THROWS_AS(addresses(input), Problem);
    CHECK(candidate(printer.host, 1900, ""));
    CHECK(candidate(printer.host, 1900, "ST: AC:3DPRINTER:"));
    CHECK_FALSE(candidate(printer.host, 1900, "television"));
    CHECK_FALSE(candidate(printer.host, 1901, ""));
    CHECK_FALSE(candidate("8.8.8.8", 1900, ""));
    for (auto url : {"http://other:18088/flv", "http://192.168.10.42:8080/flv", "http://user@192.168.10.42:18088/flv",
                     "http://192.168.10.42:18088@other/flv", "file:///tmp/test"})
        CHECK_FALSE(camera_url(printer.host, url));
}

TEST_CASE("Camera and light reports are independent of print authorization", "[lan]")
{
    State state(printer, "certificate");
    CHECK(state.report().camera == CameraAvailability::Unknown);
    state.apply("peripherie", {{"data", {{"camera", nullptr}}}});
    CHECK(state.report().camera == CameraAvailability::Unknown);
    state.apply("peripherie", {{"data", {{"camera", 1}}}});
    CHECK(state.report().camera == CameraAvailability::Present);
    CHECK_FALSE(state.report().camera_light.has_value());
    state.apply("light", Json::parse(R"({"data":{"lights":[{"type":3,"status":0},{"type":2,"status":1}]}})"));
    CHECK(state.report().camera_light == false);
    state.apply("light", {{"action", "control"}, {"data", {{"type", 3}, {"status", true}}}});
    state.apply("light", {{"data", {{"type", 2}, {"status", 0}}}});
    CHECK(state.report().camera_light == true);
    state.apply("light", {{"data", {{"type", 3}, {"status", 12}}}});
    CHECK_FALSE(state.report().camera_light.has_value());
    state.apply("light", {{"data", {{"type", 3}, {"status", 1}}}});
    state.apply("light", Json::parse(R"({"data":{"lights":[{"type":2,"status":0}]}})"));
    CHECK_FALSE(state.report().camera_light.has_value());
    state.apply("light", {{"state", "failed"}, {"action", "control"}, {"code", 501}});
    CHECK(state.light_refusals == 1);
    state.apply("info", {{"data", info}});
    state.apply("peripherie", {{"data", {{"camera", false}}}});
    CHECK(state.report().camera == CameraAvailability::Missing);
    CHECK(state.camera().empty());
    state.apply("video", {{"action", "stopCapture"}, {"state", "failed"}});
    CHECK(state.capture_count == 0);
    state.apply("video", {{"action", "startCapture"}, {"data", {{"urls", {{"rtspUrl", "http://other:18088/video"}}}}}});
    CHECK(state.capture_failed);
    CHECK(state.capture_url.empty());
    CHECK(state.report().error == 0);
    CHECK_FALSE(camera_url(printer.host, "http://192.168.10.42:18088/video\n"));
    CHECK_FALSE(camera_url(printer.host, "http://192.168.10.42:18088/video#fake"));
}

TEST_CASE("LAN reports redact connection details and merge partial jobs", "[lan]")
{
    auto state  = idle();
    auto report = state.report();
    CHECK(report.camera == CameraAvailability::Present);
    CHECK(report.name == "Studio printer");
    CHECK(report.slots.size() == 3);
    CHECK(report.slots.back().color == "#FF0003");
    CHECK(report.device.fingerprint.size() == 64);
    CHECK(report.device.fingerprint.find("private") == std::string::npos);
    state.apply("print", {{"state", "preheating"}, {"data", {{"taskid", "-1"}, {"filename", "/first.gcode"}}}});
    CHECK_FALSE(state.started("other.gcode"));
    CHECK(state.started("first.gcode"));
    state.apply("print", {{"state", "updated"}, {"data", {{"progress", 42}, {"remain_time", 12}, {"curr_layer", 5}}}});
    auto metrics = state.report();
    CHECK(metrics.bed == 60);
    CHECK(metrics.nozzle == 210);
    CHECK(metrics.progress == 42);
    CHECK(metrics.minutes == 12);
    CHECK(metrics.layer == 5);
    Control request{metrics.device, metrics.task, Action::Pause};
    CHECK(state.can_control(request));
    state.apply("info", {{"data", {{"project", {{"task_id", -1}, {"filename", "next.gcode"}, {"state", "downloading"}}}}}});
    CHECK_FALSE(state.started("next.gcode"));
    CHECK_FALSE(state.can_control(request));
    CHECK_FALSE(state.report().progress.has_value());
    state.apply("print", {{"state", "failed"}, {"code", 10115}});
    CHECK(state.refusal == 10115);
    state.apply("info", {{"data", {{"project", nullptr}, {"last_project", {{"filename", "next.gcode"}, {"state", "finished"}}}}}});
    CHECK(state.report().task == "");
    CHECK(state.report().job.empty());
    CHECK_FALSE(state.started("next.gcode"));
}

TEST_CASE("Kobra 4 starts require the reviewed printer and fresh spools", "[lan]")
{
    auto state   = idle();
    auto request = command(state);
    auto slots   = state.report().slots;
    CHECK(state.mapping(request).at("ams_box_mapping")[0].at("ams_index") == 2);
    State changed(printer, "different certificate");
    changed.apply("info", {{"data", info}});
    CHECK_THROWS_AS(changed.validate(request.device), Problem);
    auto wrong     = printer;
    wrong.model_id = "20030";
    CHECK_FALSE(State(wrong, "certificate").report().supported);
    for (auto data :
         {Json{{"state", "busy"}}, Json{{"state", "unknown"}}, Json{{"model", "Kobra 4 Max"}}, Json{{"project", {{"task_id", -1}}}}}) {
        auto copy = state;
        copy.apply("info", {{"data", data}});
        CHECK_THROWS_AS(copy.mapping(request), Problem);
    }
    auto malformed = state;
    malformed.apply("info", {{"data", {{"state", "free"}, {"project", "bad report"}}}});
    CHECK_THROWS_AS(malformed.mapping(request), Problem);
    auto fault = state;
    fault.apply("multiColorBox", {{"data", {{"code", 12}}}});
    CHECK_THROWS_AS(fault.mapping(request), Problem);
    auto external    = request;
    external.targets = {std::nullopt};
    CHECK(state.mapping(external).at("use_ams") == false);
    for (auto data : {Json{{"loaded", 0}}, Json{{"type", "PETG"}}}) {
        auto copy = state;
        copy.apply("extfilbox", {{"data", data}});
        CHECK_THROWS_AS(copy.mapping(external), Problem);
    }
    auto sensor = state;
    sensor.apply("extfilbox", {{"data", {{"loaded", 0}, {"type", "PLA"}}}});
    auto observations = sensor.holder_count;
    sensor.apply("extfilbox", {{"data", {{"type", "PLA"}}}});
    sensor.apply("extfilbox", {{"state", "pending"}, {"data", Json::object()}});
    sensor.apply("extfilbox", {{"state", "done"}, {"data", Json::object()}});
    sensor.apply("extfilbox", {{"action", "auto"}, {"data", {{"current_filament", "0-1"}}}});
    CHECK(sensor.holder_count == observations);
    CHECK_THROWS_AS(sensor.mapping(external), Problem);
    sensor.apply("extfilbox", {{"data", {{"loaded", true}, {"type", "PLA"}}}});
    CHECK_FALSE(sensor.mapping(external).at("use_ams").get<bool>());

    auto inventory = state.boxes_count;
    state.apply("multiColorBox", {{"action", "getInfo"}, {"state", "pending"}, {"data", Json::object()}});
    state.apply("multiColorBox", {{"action", "getInfo"}, {"state", "done"}, {"data", Json::object()}});
    CHECK(state.boxes_count == inventory);
    CHECK(state.report().slots == slots);
    request.paints.push_back({1, "PLA", "#FF0003"});
    request.targets.push_back(slots[0]);
    auto entries = state.mapping(request).at("ams_box_mapping");
    CHECK(entries[1].at("ams_index") == 0);
    CHECK(entries[1].at("ams_color") == Json::array({125, 22, 33}));
    auto other      = slots[2];
    other.box       = 1;
    auto recolored  = slots[2];
    recolored.color = "#111111";
    for (auto target : std::vector<std::optional<Spool>>{slots[0], slots[1], other, recolored, std::nullopt}) {
        auto copy       = request;
        copy.targets[0] = target;
        CHECK_THROWS_AS(state.mapping(copy), Problem);
    }
    state.apply("multiColorBox", Json::parse(R"({"data":{"id":0,"slots":[{"index":2,"edit_status":2}]}})"));
    CHECK_THROWS_AS(state.mapping(request), Problem);
}

TEST_CASE("LAN hardware IDs and optional names must agree with the reviewed printer", "[lan]")
{
    for (auto [id, name] : std::map<std::string, std::string>{{"20024", "Kobra 3"},
                                                              {"20025", "Kobra S1"},
                                                              {"20026", "Kobra 3 Max"},
                                                              {"20027", "Kobra 3 V2"},
                                                              {"20028", "Kobra 4"},
                                                              {"20029", "Kobra S1 Max"},
                                                              {"20030", "Kobra X"},
                                                              {"20032", "Kobra 3 Max V2"}}) {
        INFO(name);
        auto device     = printer;
        device.model_id = id;
        device.model    = name + " Combo";
        State state(device, "certificate");
        auto  model = "Anycubic " + name;
        state.apply("info", {{"data", {{"model", model}, {"state", "free"}, {"project", nullptr}}}});
        auto report = state.report();
        REQUIRE(report.matches(model));
        PrintRequest request{report.device, {model + " 0.4 nozzle", model, "0.4"}, {}, {{0, "PLA", "#FF0003"}}, {std::nullopt}};
        CHECK_FALSE(state.mapping(request).at("use_ams").get<bool>());
        auto other          = name == "Kobra 3" ? "Anycubic Kobra 3 V2" : "Anycubic Kobra 3";
        auto wrong          = request;
        wrong.profile.model = other;
        CHECK_THROWS_AS(state.mapping(wrong), Problem);
        state.apply("info", {{"data", {{"model", other}}}});
        CHECK_FALSE(state.report().supported);
        CHECK_THROWS_AS(state.mapping(request), Problem);
        device.model.clear();
        CHECK(State(device, "certificate").report().matches(model));
    }
    auto unknown     = printer;
    unknown.model_id = "99999";
    CHECK_FALSE(State(unknown, "certificate").report().supported);
}

TEST_CASE("LAN transfer accepts only the exact reviewed slice", "[lan]")
{
    auto request = command(idle());
    auto bytes   = "; paint_info = " + Json::array({paint}).dump() +
                 "\n; HEADER_BLOCK_END\n; printer_model = Anycubic Kobra 4\n"
                 "; printer_settings_id = Anycubic Kobra 4 0.4 nozzle\n; nozzle_diameter = 0.4\n";
    CHECK_THROWS_AS(validate_slice(request), Problem);
    request.gcode = std::make_shared<const std::string>(bytes);
    CHECK_NOTHROW(validate_slice(request));
    CHECK(slice_paints(bytes) == request.paints);
    for (auto key : {"Kobra 4", "0.4", "PLA", "paint_index"}) {
        auto copy            = bytes;
        copy[copy.find(key)] = 'x';
        request.gcode        = std::make_shared<const std::string>(copy);
        CHECK_THROWS_AS(validate_slice(request), Problem);
    }
    request.gcode           = std::make_shared<const std::string>(bytes);
    request.paints[0].color = "#999999";
    CHECK_THROWS_AS(validate_slice(request), Problem);
    CHECK_THROWS_AS(slice_paints("; paint_info = []\n"), Problem);
}

TEST_CASE("A partial update cannot authorize a command for a cached task", "[lan]")
{
    auto state = idle();
    state.apply("info", {{"data", {{"state", "busy"}, {"project", {{"task_id", -1}, {"filename", "first.gcode"}}}}}});
    auto    active = state.report();
    Control pause{active.device, active.task, Action::Pause};
    REQUIRE(state.can_control(pause));
    auto previous = state.project_count;
    state.apply("info", {{"data", {{"state", "free"}}}});
    CHECK(state.project_count == previous);
    state.apply("info", {{"data", {{"state", "busy"}, {"project", {{"task_id", -1}}}}}});
    CHECK_FALSE(state.can_control(pause));
}
