// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#ifdef KLEIN_CATCH2_V3
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
using Catch::Approx;
#else
#include <catch2/catch.hpp>
#endif
#include "application/Design.hpp"
#include <cmath>

using namespace SlicerKlein::App;

namespace {
void require_closed(const Part& p)
{
    auto report = analyze(p);
    REQUIRE(report.open_edges == 0);
    REQUIRE(report.nonmanifold == 0);
    REQUIRE(report.degenerate == 0);
    REQUIRE(report.volume > 0);
}
} // namespace

TEST_CASE("Stacks preserve placement, materials and paint without modifying the project", "[design][placement]")
{
    auto base = primitive(Shape::Box, 24, 6);
    base.place(130, 130);
    base.overrides["wall_loops"] = "3";
    auto upper                   = primitive(Shape::Box, 8, 8);
    upper.position               = Vec(134, 130, 6);
    upper.slot                   = 2;
    upper.facets[0]              = {3, 0, 0, 0};
    auto cap                     = primitive(Shape::Cylinder, 4, 2);
    cap.position                 = Vec(134, 130, 14);
    auto other                   = base;
    other.place(50, 50);
    const Vec bed(260, 260, 260);
    Plate     plate{"Stack", {cap, base, upper, other}, 0};
    REQUIRE(plate.issue(bed).empty());
    REQUIRE_NOTHROW(check_contact(base, upper));
    auto stack = print_stacks(plate);
    REQUIRE(stack.size() == 2);
    REQUIRE(stack[0].bounds().sizes().isApprox(Vec(24, 24, 16)));
    REQUIRE(stack[0].volumes.size() == 3);
    REQUIRE(stack[0].volumes[0].overrides == base.overrides);
    REQUIRE(stack[0].volumes[1].overrides.empty());
    REQUIRE(stack[0].volumes[1].slot == 2);
    REQUIRE(stack[0].facets.at(base.mesh->size() / 3) == upper.facets.at(0));
    REQUIRE(plate.parts.size() == 4);
    REQUIRE(plate.parts[2].volumes.empty());
    plate.arrange(bed);
    REQUIRE(plate.issue(bed).empty());
    REQUIRE((plate.parts[2].position - plate.parts[1].position).isApprox(Vec(4, 0, 6)));
    plate.choose(1, true);
    plate.choose(2, true);
    plate.move_selection(Vec(7, -3, -10));
    REQUIRE(plate.parts[1].position.z() == 0);
    REQUIRE(plate.parts[0].position.z() == 14);
    REQUIRE(print_stacks(plate).size() == 2);
    auto copies = plate;
    copies.parts.insert(copies.parts.end(), plate.parts.begin(), plate.parts.end());
    copies.arrange(bed, 6, false, plate.parts.size());
    REQUIRE(copies.issue(bed).empty());
    REQUIRE(print_stacks(copies).size() == 4);
    Project p;
    p.plate() = plate;
    p.distribute(Vec(30, 30, 30), 6, false);
    REQUIRE(p.plates.size() == 2);
    REQUIRE(p.plate().parts.size() == 3);
    REQUIRE(print_stacks(p.plate()).size() == 1);
}

TEST_CASE("Quarter turns preserve contact on fractional layer heights", "[design][placement]")
{
    auto top = primitive(Shape::Box, 6, 3.2f);
    for (float height : {.4f, 1.2f, 3.8f, 10.f, 18.75f}) {
        auto base = primitive(Shape::Box, 20, height);
        base.place(130, 130);
        for (float scale : {1.f, .7f, 1.3f}) {
            base.scale = scale;
            for (float angle : {0.f, 90.f, 180.f, 270.f}) {
                CAPTURE(height, scale, angle);
                top.rotation.x() = angle;
                top.position     = face_plane(base, Side::Top).origin;
                REQUIRE_NOTHROW(check_contact(base, top));
                REQUIRE(print_stacks(Plate{"Stack", {base, top}}).size() == 1);
                top.position.z() += .01f;
                REQUIRE_THROWS(check_contact(base, top));
            }
        }
    }
}

TEST_CASE("An overlapping bounding box alone cannot support a model", "[design][placement]")
{
    auto tray = make_structure({Structure::Tray, 36, 24, 8, 3, 2});
    tray.place(100, 100);
    auto block     = primitive(Shape::Box, 8, 4);
    block.position = Vec(100, 100, 8);
    Plate     plate{"Tray", {tray, block}, 1};
    const Vec bed(260, 260, 260);
    auto&     top = plate.parts[1];
    REQUIRE_THROWS(check_contact(tray, top));
    REQUIRE_THROWS(print_stacks(plate));
    top.position.z() = 2;
    REQUIRE_NOTHROW(check_contact(tray, top));
    REQUIRE(print_stacks(plate).size() == 1);
    top.position.z() = 1;
    REQUIRE_THROWS(check_contact(tray, top));
    REQUIRE_THROWS(print_stacks(plate));
    top.position.z() = 8.01f;
    REQUIRE_FALSE(plate.issue(bed).empty());
    top.position.z()         = 2;
    plate.parts[0].printable = false;
    REQUIRE_FALSE(plate.issue(bed).empty());
    REQUIRE_THROWS(print_stacks(plate));
    top.position.z() = -1;
    REQUIRE_FALSE(plate.issue(bed).empty());
    top.position.z() = 258;
    REQUIRE_FALSE(plate.issue(bed).empty());
    auto assembly = assemble({tray, block});
    REQUIRE_THROWS(check_assembly_support(assembly));
    translate_volume(assembly, 1, Vec(0, 0, -6));
    REQUIRE_NOTHROW(check_assembly_support(assembly));
}

TEST_CASE("Common structures are closed solids in millimetres", "[design]")
{
    for (auto type : {Structure::Box, Structure::RoundBox, Structure::Cylinder, Structure::Tube, Structure::Hexagon, Structure::Slot,
                      Structure::Tray, Structure::Tag, Structure::Sphere, Structure::Cone}) {
        CAPTURE(int(type));
        auto part = make_structure({type, 36, 16, 6});
        require_closed(part);
        REQUIRE(has_flat_base(part) == (type != Structure::Sphere));
        REQUIRE(part.bounds().sizes().z() == Approx(type == Structure::Sphere ? 36 : 6));
    }
    REQUIRE(analyze(make_structure({Structure::Tray, 36, 16, 6})).volume == Approx(36 * 16 * 6 - 32 * 12 * 4));
    REQUIRE(analyze(make_structure({Structure::Tube, 10, 10, 5})).volume == Approx(5 * M_PI * (25 - 9)).epsilon(.002));
    REQUIRE(make_structure({Structure::Hexagon, 10}).bounds().sizes().y() == Approx(10));
    require_closed(make_structure({Structure::Slot, 8, 24, 1}));
    require_closed(make_structure({Structure::Slot, 8, 8, 1}));
    require_closed(make_structure({Structure::Tag, 30, 7, 3, 0, 0, 5}));
    REQUIRE_THROWS(make_structure({Structure::Tube, 4}));
    REQUIRE_THROWS(make_structure({Structure::RoundBox, 4, 10, 1, 3}));
    REQUIRE_THROWS(make_structure({Structure::Tray, 30, 10, 2}));
    REQUIRE_THROWS(make_structure({Structure::Tag, 12, 16, 4}));
    REQUIRE_THROWS(make_structure({Structure::Box, NAN}));
}

TEST_CASE("Raised, recessed and through features follow the chosen face", "[design]")
{
    auto base         = primitive(Shape::Box, 10, 10);
    base.scale        = 2;
    base.slot         = 3;
    base.rotation.z() = 90;
    base.place(75, 85);
    base.overrides["wall_loops"] = "4";
    base.facets[0]               = {3, 0, 0, 0};
    auto tool                    = make_structure({Structure::Box, 4, 6, 2});
    for (auto side : {Side::Top, Side::Front, Side::Back, Side::Right, Side::Left, Side::Bottom}) {
        CAPTURE(int(side));
        Placement               placement{Relief::Raise, face_plane(base, side), 1, -2, 90};
        std::vector<SurfaceRun> surfaces;
        auto                    raised = apply_tool(base, tool, placement, &surfaces);
        size_t                  body = 0, feature = 0;
        for (auto run : surfaces)
            (run.from_tool ? feature : body) += run.triangles;
        REQUIRE(body > 0);
        REQUIRE(feature > 0);
        REQUIRE(body + feature == raised.mesh->size() / 3);
        REQUIRE(raised.volumes.empty());
        require_closed(raised);
        REQUIRE(raised.overrides == base.overrides);
        REQUIRE(raised.slot == base.slot);
        REQUIRE(raised.facets.empty());
        REQUIRE(raised.bounds().sizes().isApprox(Vec::Constant(20) + placement.plane.normal().cwiseAbs() * 2));
        REQUIRE(analyze(raised).volume == Approx(8048));
        placement.operation = Relief::Recess;
        REQUIRE(analyze(apply_tool(base, tool, placement)).volume == Approx(7952));
        placement.operation = Relief::Through;
        auto hole           = apply_tool(base, tool, placement);
        require_closed(hole);
        REQUIRE(analyze(hole).volume == Approx(7520));
    }
    auto& m     = *base.mesh;
    auto  hit   = base.transform() * ((m[0] + m[1] + m[2]) / 3);
    auto  plane = picked_plane(base, {0, hit});
    REQUIRE(plane.normal().dot((hit - base.bounds().center()).normalized()) > 0);
    require_closed(apply_tool(base, tool, {Relief::Raise, plane}));
    REQUIRE_THROWS(picked_plane(base, {-1, hit}));
    REQUIRE_THROWS(apply_tool(base, tool, {Relief::Through, face_plane(base, Side::Front), 40}));
    REQUIRE_THROWS(apply_tool(base, lettering("A A", 5, 1), {Relief::Raise, face_plane(base, Side::Top), 10}));
    REQUIRE_THROWS(apply_tool(base, lettering("Label", 5, 1), {Relief::Raise, face_plane(base, Side::Top), 30, 0, 0, true}));
    auto recess = apply_tool(base, make_structure({Structure::Cone, 8, 8, 4}), {Relief::Recess, face_plane(base, Side::Top)});
    require_closed(recess);
    REQUIRE(analyze(recess).volume == Approx(8000 - M_PI * 16 * 4 / 3).epsilon(.001));
    REQUIRE_THROWS(lettering(" ", 5, 1));
    REQUIRE_THROWS(lettering("two\nlines", 5, 1));
    for (auto style : {LetterStyle::Bold, LetterStyle::Regular, LetterStyle::Mono, LetterStyle::Serif}) {
        auto word  = lettering("CAD", 12, 1, style);
        auto label = apply_tool(base, word, {Relief::Raise, face_plane(base, Side::Front), 0, 0, 25, true});
        require_closed(label);
        REQUIRE(label.bounds().sizes().y() == Approx(21));
        auto engraved = apply_tool(base, word, {Relief::Recess, face_plane(base, Side::Front), 0, 0, 25, true});
        require_closed(engraved);
        REQUIRE(analyze(engraved).volume < 8000);
    }
}

TEST_CASE("Equal cuts keep material, dimensions and volume for transformed solids", "[design]")
{
    auto p = make_structure({Structure::Box, 20, 30, 10});
    p.place(60, 70);
    p.slot         = 2;
    p.rotation.z() = 90;
    for (int axis = 0; axis < 3; ++axis) {
        auto pieces = equal_sections(p, axis, 5);
        REQUIRE(pieces.size() == 5);
        for (auto& piece : pieces) {
            require_closed(piece);
            REQUIRE(piece.slot == 2);
            REQUIRE(analyze(piece).volume == Approx(1200));
            REQUIRE(piece.bounds().sizes()[axis] == Approx(p.bounds().sizes()[axis] / 5));
        }
    }
    REQUIRE_THROWS(equal_sections(p, 3, 2));
    REQUIRE_THROWS(equal_sections(p, 1, 1));
    REQUIRE_THROWS(equal_sections(p, 1, 13));
    REQUIRE_THROWS(cut(p, 2, NAN));
    p.position.z() = 8;
    auto connected = cut(p, 2, 5, 3);
    for (auto& half : connected)
        require_closed(half);
    REQUIRE(connected.front().bounds().sizes().z() == Approx(8.2));
    REQUIRE(connected.back().bounds().sizes().z() == Approx(5));
    REQUIRE_THROWS(cut(p, 2, 7, 3));
    REQUIRE_THROWS(cut(p, 2, 5, 22));
    REQUIRE_THROWS(cut(make_structure({Structure::Tube, 18, 18, 20}), 2, 10, 3));
}

TEST_CASE("Cutting a base keeps a picked inclined face usable for lettering", "[design]")
{
    auto block         = make_structure({Structure::Box, 36, 24, 8});
    block.rotation.x() = 25;
    block.place(130, 130);
    REQUIRE_FALSE(has_flat_base(block));
    auto wedge = cut(block, 2, 6).at(1);
    REQUIRE(has_flat_base(wedge));
    const auto& m = *wedge.mesh;
    auto        t = wedge.transform();
    for (size_t i = 0; i < m.size(); i += 3) {
        Vec  hit   = t * ((m[i] + m[i + 1] + m[i + 2]) / 3);
        auto plane = picked_plane(wedge, {int(i / 3), hit});
        if (plane.normal().z() < .85f)
            continue;
        REQUIRE(plane.normal().z() == Approx(std::cos(25 * M_PI / 180)).epsilon(1.e-4));
        auto raised = apply_tool(wedge, lettering("K4", 4, .8), {Relief::Raise, plane, 0, 0, 0, true});
        require_closed(raised);
        REQUIRE(has_flat_base(raised));
        REQUIRE(analyze(raised).volume > analyze(wedge).volume);
        return;
    }
    FAIL("No inclined face found");
}

TEST_CASE("Joining requires a connected solid and subtraction needs overlap", "[design]")
{
    auto box           = make_structure({});
    auto upper         = box;
    upper.position.z() = 20;
    auto stack         = combine({box, upper}, Boolean::Union);
    require_closed(stack);
    REQUIRE(stack.bounds().sizes().z() == Approx(40));
    upper.position.z() = 20.5;
    REQUIRE_THROWS(combine({box, upper}, Boolean::Union));
    REQUIRE_THROWS(combine({box, upper}, Boolean::Subtract));
    REQUIRE_THROWS(combine({box, upper}, Boolean::Intersect));
    REQUIRE(split_shells(merged_mesh({box, upper})).size() == 2);
}
