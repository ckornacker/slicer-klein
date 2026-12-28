// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Slicing.hpp"
#include <optional>

namespace SlicerKlein::App {
using Results = std::map<size_t, std::shared_ptr<Result>>;

// All plate operations target the active plate on a private edit copy.
void append_plate(Project& project, std::string name, bool duplicate = false);
void remove_plate(Project& project);
void move_plate(Project& project, size_t index);
void set_layer_action(Project& project, double z, std::optional<unsigned> slot, std::optional<std::string> command);

// Capture on the document owner, run on a worker, publish back on the owner.
// A missing index selects every populated plate.
class SlicePlan
{
public:
    SlicePlan(const History& history, std::optional<size_t> plate);
    Results run(const Profiles&                       profiles,
                const fs::path&                       engine,
                const std::atomic_bool&               cancel,
                std::function<void(int, std::string)> progress = {}) const;
    void    publish(const History& history, Results& results, const Results& batch) const;

private:
    Project             snapshot;
    std::string         document;
    size_t              generation;
    std::vector<size_t> indices;
    bool                all;
};

// Both callers validate a private copy before publishing a single history entry.
bool prepare_edit(const Profiles& profiles, Project& next);
void commit_edit(History& history, Results& results, Project next);
void calibration_plates(
    Project& p, const Profiles& profiles, const std::string& key, const std::string& name, const std::vector<std::string>& values);
int intersect_plate(const Plate& plate, const Eigen::Vector3d& start, const Eigen::Vector3d& dir, int* face, Vec* point, int only = -1);
} // namespace SlicerKlein::App
