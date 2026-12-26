#define CATCH_CONFIG_RUNNER
#include <catch2/catch.hpp>
#include "application/Workspace.hpp"
#include <fstream>

using namespace Slic3r::App;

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
const fs::path cube = fs::path(TEST_DATA_DIR) / "20mm_cube.obj";
} // namespace

int main(int argc, char** argv) { return Catch::Session().run(argc, argv); }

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

#include "application/Geometry.hpp"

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
