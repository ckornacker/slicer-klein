// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-FileCopyrightText: 2026 Nino Bondonno
// SPDX-License-Identifier: GPL-3.0-or-later AND MIT
#pragma once
#include <string_view>

namespace SlicerKlein::App::Lan {
// The slicer's machine_model files use names, while LAN Mode identifies hardware
// by number. Only this protocol boundary needs the correspondence.
struct Model
{
    std::string_view id, name;
};
inline constexpr Model models[] = {
    {"20024", "Anycubic Kobra 3"},    {"20025", "Anycubic Kobra S1"},       {"20026", "Anycubic Kobra 3 Max"},
    {"20027", "Anycubic Kobra 3 V2"}, {"20028", "Anycubic Kobra 4"},        {"20029", "Anycubic Kobra S1 Max"},
    {"20030", "Anycubic Kobra X"},    {"20032", "Anycubic Kobra 3 Max V2"},
};

inline bool supported_model(std::string_view name)
{
    for (auto& model : models)
        if (model.name == name)
            return true;
    return false;
}
} // namespace SlicerKlein::App::Lan
