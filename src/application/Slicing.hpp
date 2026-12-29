// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Profiles.hpp"
#include <atomic>
#include <chrono>
#include <functional>

namespace SlicerKlein::App {
enum class Feature { Wall, Infill, Support, Surface, Other };
struct Path
{
    Vec      start, end;
    Feature  feature;
    float    width, height;
    float    speed = 0, temperature = 0, fan = 0;
    unsigned slot = 1, offset = 0;
    float    flow() const { return width * height * speed; }
};
struct Layer
{
    float  z;
    size_t end;
    float  seconds = 0;
};
enum class Event { Travel, Retract, Prime, Wipe, Seam };
struct Marker
{
    Vec    from, to;
    Event  type;
    size_t path, layer;
};
struct SlicedPackage;
struct Result
{
    std::string                          gcode, duration, grams, warning, machine;
    std::shared_ptr<const SlicedPackage> package;
    Bounds                               extent;
    std::vector<Layer>                   layers;
    std::vector<Path>                    paths;
    std::vector<Marker>                  events;
    std::string                          cost, changes, weights;
    std::array<double, 5>                seconds{};
    // Positive extrusion in mm of input filament, grouped by slot.
    std::map<unsigned, std::array<double, 4>> filament_mm;
};

std::string           export_stem(const Project& p, const std::string& project_name, const std::string& pattern);
Result post_process(const Result& original, const fs::path& program, std::chrono::milliseconds timeout = std::chrono::minutes(2));
void                  export_paths(const fs::path& path, const Result& result);
std::vector<unsigned> package_plates(const fs::path& path);
Result                read_package(const fs::path& path, unsigned plate, const std::atomic_bool& cancel);
Result                read_gcode(const fs::path& path, const std::atomic_bool& cancel);
void                  export_package(const fs::path& path, const Result& result);
void                  export_gcode(const fs::path& path, const Result& result);
Result                parse_gcode(std::string text, const std::atomic_bool& cancel);
Result                slice(const Profiles&                       profiles,
                            const Project&                        snapshot,
                            const fs::path&                       engine,
                            const std::atomic_bool&               cancel,
                            std::function<void(int, std::string)> progress = {});
} // namespace SlicerKlein::App
