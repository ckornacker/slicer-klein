// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-FileCopyrightText: 2026 Nino Bondonno
// SPDX-License-Identifier: GPL-3.0-or-later AND MIT
#pragma once

#include <gio/gio.h>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace SlicerKlein::App::Lan {
enum class Error { Unavailable, Cloud, Busy, Changed, Filament, Refused, Slice, Uncertain, Cancelled, TooManyHosts };
struct Problem
{
    Error reason = Error::Unavailable;
    int   code   = 0;
};

// Strict, deduplicated private IPv4 input for both preferences and connections.
std::vector<std::string> addresses(std::string input);

struct Device
{
    std::string address, fingerprint;
};
enum class Status { Unavailable, Cloud, Unknown, Idle, Busy, Printing, Paused };
struct Spool
{
    int         box = -1, index = -1;
    std::string material, color;
    bool        operator==(const Spool& other) const
    {
        return box == other.box && index == other.index && material == other.material && color == other.color;
    }
};
enum class CameraAvailability { Unknown, Missing, Present };
struct Report
{
    Device                device;
    Status                status = Status::Unavailable;
    std::string           model, name, firmware, job, task;
    bool                  supported = false;
    CameraAvailability    camera    = CameraAvailability::Unknown;
    std::optional<bool>   camera_light;
    int                   error = 0;
    std::optional<double> bed, nozzle, progress, minutes, layer, total;
    std::vector<Spool>    slots;
    bool                  matches(std::string_view expected) const { return supported && model == expected; }
};

struct Paint
{
    unsigned    index = 0;
    std::string material, color;
    bool        operator==(const Paint& other) const { return index == other.index && material == other.material && color == other.color; }
};
// Read the actual engine header for review. The transport validates it again before sending.
std::vector<Paint> slice_paints(std::string_view bytes);

// Copied from the selected installed profile, independently of the printer
// report and the engine's G-code footer.
struct PrintProfile
{
    std::string machine, model, nozzle;
};
struct PrintRequest
{
    Device                             device;
    PrintProfile                       profile;
    std::shared_ptr<const std::string> gcode;
    std::vector<Paint>                 paints;
    std::vector<std::optional<Spool>>  targets; // nullopt denotes the external spool
};
enum class Action { Pause, Resume, Stop };
struct Control
{
    Device      device;
    std::string task;
    Action      action;
};
using Command                      = std::variant<PrintRequest, Control>;
using Progress                     = std::function<void(int)>;
using Reports                      = std::vector<Report>;
template<class T> using Completion = std::function<void(std::variant<T, Problem>)>;
using Update                       = std::function<void(const Report&)>;
enum class CameraError { Missing, Stream, Connection, NoDecoder, Decode, Interrupted };
// The LAN worker opens and validates the response. The viewer consumes the
// encoded stream and may receive a later error if the camera disappears.
using CameraStream = std::shared_ptr<GInputStream>;
using Video        = std::variant<CameraStream, CameraError>;
using CameraUpdate = std::function<void(Video)>;

// All calls and callbacks run on the creating main context. Only one foreground
// operation at a time. Closing a view detaches its callbacks synchronously.
class PrinterService
{
public:
    virtual ~PrinterService() = default;
    // Only nullopt requests discovery. An empty address string is invalid.
    virtual void check(std::optional<std::string> hosts, Completion<Reports> done)       = 0;
    virtual void execute(Command command, Progress progress, Completion<Report> done)    = 0;
    virtual void cancel()                                                                = 0;
    virtual void select(const Device& device)                                            = 0;
    virtual void watch(Device device, Update update, std::function<void()> disconnected) = 0;
    virtual void set_light(Device device, bool on, Completion<Report> done)              = 0;
    virtual void camera(CameraUpdate show)                                               = 0; // empty stops video
    virtual void unwatch()                                                               = 0;
    virtual void release()                                                               = 0;
};
std::unique_ptr<PrinterService> printer_service();
} // namespace SlicerKlein::App::Lan
