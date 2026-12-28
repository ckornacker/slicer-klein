#pragma once
#include "Slicing.hpp"

namespace SlicerKlein::App {
using Results = std::map<size_t, std::shared_ptr<Result>>;

// Both callers validate a private copy before publishing a single history entry.
bool prepare_edit(const Profiles& profiles, Project& next);
void commit_edit(History& history, Results& results, Project next);
void calibration_plates(
    Project& p, const Profiles& profiles, const std::string& key, const std::string& name, const std::vector<std::string>& values);
int intersect_plate(const Plate& plate, const Eigen::Vector3d& start, const Eigen::Vector3d& dir, int* face, Vec* point, int only = -1);
} // namespace SlicerKlein::App
