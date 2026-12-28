// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-FileCopyrightText: 2026 Nino Bondonno
// SPDX-License-Identifier: GPL-3.0-or-later AND MIT
#include "Network.hpp"
#include <libsoup/soup.h>
#include <cstring>
#include <fcntl.h>
#include <glib-unix.h>
#include <gio/gunixinputstream.h>
#include <gio/gunixoutputstream.h>

namespace SlicerKlein::App::Lan {
namespace {
using namespace std::chrono_literals;

// Only the response body reaches GTK. Keep the printer's signed URL and
// request policy here, including when using the info report's fallback URL.
std::optional<CameraError> connect_camera(const std::string& url, GCancellable* stop, std::promise<Video>& ready)
{
    g_autoptr(SoupSession) session = soup_session_new();
    soup_session_set_timeout(session, 10);
    soup_session_set_proxy_resolver(session, nullptr);
    g_autoptr(SoupMessage) message = soup_message_new("GET", url.c_str());
    if (!message)
        return CameraError::Stream;
    soup_message_add_flags(message, SOUP_MESSAGE_NO_REDIRECT);
    g_autoptr(GInputStream) body = soup_session_send(session, message, stop, nullptr);
    if (!body)
        return CameraError::Connection;
    auto status = soup_message_get_status(message);
    if (status != 200 && status != 206)
        return CameraError::Stream;

    // Keep libsoup reads and finalization on this same thread. The bounded
    // pipe carries only encoded FLV data and allows independent cancellation.
    guint8 header[9];
    gsize  size = 0;
    if (!g_input_stream_read_all(body, header, sizeof header, &size, stop, nullptr))
        return CameraError::Connection;
    if (size != sizeof header || std::memcmp(header, "FLV", 3) != 0 || header[3] != 1)
        return CameraError::Decode;
    int fds[2];
    if (!g_unix_open_pipe(fds, O_CLOEXEC | O_NONBLOCK, nullptr))
        return CameraError::Connection;
    CameraStream input(g_unix_input_stream_new(fds[0], true), g_object_unref);
    g_autoptr(GOutputStream) output = g_unix_output_stream_new(fds[1], true);
    if (!g_output_stream_write_all(output, header, size, nullptr, stop, nullptr))
        return CameraError::Connection;
    ready.set_value(std::move(input));
    g_output_stream_splice(output, body, G_OUTPUT_STREAM_SPLICE_CLOSE_TARGET, stop, nullptr);
    return {};
}
} // namespace

Camera::Camera(Session& session) : deadline(Clock::now() + 1s)
{
    // Kobra 4 firmware can require a stop/start transition.
    session.command("video", "stopCapture", nullptr);
}

Camera::~Camera()
{
    if (transfer.joinable()) {
        g_cancellable_cancel(cancel.get());
        transfer.join();
    }
}

std::optional<Video> Camera::poll(Session& session)
{
    if (transfer.joinable()) {
        if (!opening.valid())
            return {};
        if (opening.wait_for(0s) == std::future_status::ready)
            return opening.get();
        if (Clock::now() >= deadline)
            return CameraError::Connection;
        return {};
    }
    const auto& state = session.state();
    if (!started) {
        if (Clock::now() >= deadline) {
            started = state.capture_count;
            session.command("video", "startCapture", nullptr);
            deadline = Clock::now() + 4s;
        }
        return {};
    }
    bool answered = state.capture_count != *started;
    if (answered && state.capture_failed)
        return CameraError::Stream;
    if ((!answered || state.capture_url.empty()) && Clock::now() < deadline)
        return {};
    auto url = answered && !state.capture_url.empty() ? state.capture_url : state.camera();
    if (url.empty())
        return CameraError::Stream;
    // Leave status, light controls and cancellation responsive during HTTP setup.
    deadline = Clock::now() + 15s;
    std::promise<Video> ready;
    opening  = ready.get_future();
    transfer = std::thread([url = std::move(url), stop = cancel.get(), ready = std::move(ready)]() mutable {
        if (auto error = connect_camera(url, stop, ready))
            ready.set_value(*error);
    });
    return {};
}

void Camera::stop(Session& session)
{
    if (started)
        session.command("video", "stopCapture", nullptr);
}
} // namespace SlicerKlein::App::Lan
