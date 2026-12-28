// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Workspace.hpp"
#include <manifold/manifold.h>

// Shared boundary between the immutable project meshes and the solid geometry kernel.
namespace SlicerKlein::App::detail {
manifold::Manifold solid(const Part& part);
Part               model(const manifold::MeshGL& data, std::string name, unsigned slot);
Part               model(const manifold::Manifold& solid, std::string name, unsigned slot = 1);
Part               inherit(Part out, const Part& original);
} // namespace SlicerKlein::App::detail
