// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include <gmsh.h>
#include <iostream>
#include <unistd.h>
// Isolate the CAD kernel and its global state from GTK and the slicing process.
int main(int argc, char** argv)
{
    if (argc != 3)
        return 2;
    alarm(120);
    try {
        gmsh::initialize(0, nullptr, false);
        gmsh::option::setNumber("General.Terminal", 0);
        gmsh::option::setString("Geometry.OCCTargetUnit", "MM");
        gmsh::model::add("model");
        gmsh::vectorpair shapes;
        gmsh::model::occ::importShapes(argv[1], shapes, true, "step");
        gmsh::model::occ::synchronize();
        gmsh::option::setNumber("Mesh.MeshSizeFromCurvature", 40);
        gmsh::option::setNumber("Mesh.MeshSizeMin", 0.15);
        gmsh::option::setNumber("Mesh.MeshSizeExtendFromBoundary", 0);
        gmsh::option::setNumber("General.NumThreads", 3);
        gmsh::option::setNumber("Mesh.Binary", 1);
        gmsh::model::mesh::generate(2);
        gmsh::write(argv[2]);
        gmsh::finalize();
    } catch (...) {
        std::cerr << "STEP conversion failed.\n";
        return 1;
    }
}
