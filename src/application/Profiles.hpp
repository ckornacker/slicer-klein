// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Workspace.hpp"
#include "lan/Models.hpp"

namespace SlicerKlein::App {
// Optional display assets from the model profile, shared by its nozzle variants.
struct BedAssets
{
    fs::path model, texture;
};

struct Machine
{
    std::string              name, model, nozzle, process, filament;
    Vec                      bed;
    double                   minimum, maximum;
    std::vector<std::string> processes, filaments;
    BedAssets                assets;
    bool                     tool_changes = false;
    bool                     supports_lan_printing() const { return Lan::supported_model(model); }
};

struct Field
{
    std::string                                      group, key, label, tip;
    double                                           minimum = 0, maximum = 1, step = 1;
    std::vector<std::pair<std::string, std::string>> options{};
    bool boolean() const { return options.empty() && minimum == 0 && maximum == 1 && step == 1; }
    bool accepts(const std::string& value) const;
};

class Profiles
{
public:
    static const std::set<std::string> command_keys;
    explicit Profiles(const fs::path& directory);
    fs::path                              resources() const { return resource_root; }
    const std::map<std::string, Machine>& machines() const { return printers; }
    const Machine&                        machine(const Project& project) const;
    Project                               defaults() const;
    Project                               defaults(const std::string& name) const;
    std::vector<Field>                    fields(const Project& project) const;
    std::string                           value(const Project& project, const std::string& key) const;
    static bool                           plate_field(const std::string& key);
    static bool                           object_field(const std::string& key);
    static bool                           material_field(const std::string& key);
    void                                  save_setup(const Project& project, const fs::path& path) const;
    Project                               load_setup(const fs::path& path) const;
    bool                                  import_settings(Project& project, const std::string& text) const;
    bool                                  supports_slots(const Project& project) const;
    std::set<std::string>                 adapt_settings(Project& next, const Project& previous) const;
    void                                  validate(const Project& project) const;
    static std::string                    vendor_settings(const Project& p, ProjectFormat format, const Profiles* profiles);
    static Vec                            restore_settings(Project& project, const std::string& text);
    std::vector<std::string>              compatible_slots(const Project& p) const;
    static unsigned                       slot_count(const Project& p);
    void                                  prepare(const Project& project, const fs::path& dir) const;

private:
    fs::path resource_root;
    struct Data;
    std::shared_ptr<Data>          data;
    std::map<std::string, Machine> printers;
};
std::string decimal(double number);
} // namespace SlicerKlein::App
