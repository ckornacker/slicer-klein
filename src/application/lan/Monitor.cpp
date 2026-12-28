#include "Network.hpp"
#include <libsoup/soup.h>
#include <atomic>
#include <thread>

namespace SlicerKlein::App::Lan {
namespace {

// The decoder never sees a URL. Only the monitor owns an MQTT connection.
// Cancellation interrupts both sides of the pipe, including a stalled camera.
class Decoder final : public Camera
{
    Frame                                                    show;
    std::unique_ptr<GCancellable, decltype(&g_object_unref)> stop{g_cancellable_new(), g_object_unref};
    std::thread                                              worker;

    void decode(const std::string& url)
    {
        g_autoptr(SoupSession) session = soup_session_new();
        soup_session_set_timeout(session, 10);
        soup_session_set_proxy_resolver(session, nullptr);
        g_autoptr(SoupMessage) message = soup_message_new("GET", url.c_str());
        require(message);
        soup_message_add_flags(message, SOUP_MESSAGE_NO_REDIRECT);
        g_autoptr(GInputStream) body = soup_session_send(session, message, stop.get(), nullptr);
        auto status                  = soup_message_get_status(message);
        require(body && (status == 200 || status == 206));
        auto flags = GSubprocessFlags(G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE);
        g_autoptr(GSubprocess)
            decoder = g_subprocess_new(flags, nullptr, "ffmpeg", "-nostdin", "-loglevel", "error", "-protocol_whitelist", "pipe", "-f",
                                       "flv", "-i", "pipe:0", "-an", "-vf",
                                       "fps=4,scale=640:360:force_original_aspect_ratio=decrease,pad=640:360:(ow-iw)/2:(oh-ih)/2",
                                       "-pix_fmt", "rgb24", "-f", "rawvideo", "pipe:1", nullptr);
        require(decoder);
        auto        input  = g_subprocess_get_stdin_pipe(decoder);
        auto        output = g_subprocess_get_stdout_pipe(decoder);
        std::thread feed;
        try {
            feed = std::thread([&] { g_output_stream_splice(input, body, G_OUTPUT_STREAM_SPLICE_CLOSE_TARGET, stop.get(), nullptr); });
            constexpr gsize size = frame_stride * frame_height;
            gsize           count;
            for (;;) {
                g_autofree auto pixels = static_cast<guchar*>(g_malloc(size));
                if (!g_input_stream_read_all(output, pixels, size, &count, stop.get(), nullptr) || count != size)
                    break;
                g_autoptr(GBytes) bytes = g_bytes_new_take(g_steal_pointer(&pixels), size);
                show(bytes);
                last_frame = g_get_monotonic_time();
            }
        } catch (...) {
            // Always reap the decoder, including on failure to create its feeder.
        }
        g_cancellable_cancel(stop.get());
        g_subprocess_force_exit(decoder);
        if (feed.joinable())
            feed.join();
        g_subprocess_wait(decoder, nullptr, nullptr);
    }

public:
    std::atomic<bool>   done{false};
    std::atomic<gint64> last_frame{g_get_monotonic_time()};
    Decoder(std::string url, Frame frame) : show(std::move(frame))
    {
        worker = std::thread([this, url = std::move(url)] {
            try {
                // Give the firmware a moment to open the stream. Closing the
                // dialog interrupts this delay as well as both pipe operations.
                GPollFD wake;
                if (g_cancellable_make_pollfd(stop.get(), &wake)) {
                    g_poll(&wake, 1, 600);
                    g_cancellable_release_fd(stop.get());
                }
                if (!g_cancellable_is_cancelled(stop.get()))
                    decode(url);
            } catch (...) {}
            done = true;
        });
    }
    bool stalled() const override { return done || g_get_monotonic_time() - last_frame > 15 * G_TIME_SPAN_SECOND; }
    ~Decoder() override
    {
        g_cancellable_cancel(stop.get());
        worker.join();
    }
};

} // namespace

std::unique_ptr<Camera> open_camera(Session& session, Frame frame)
{
    auto url = session.state().camera();
    require(!url.empty());
    session.command("video", "startCapture", Json::object());
    return std::make_unique<Decoder>(url, std::move(frame));
}
} // namespace SlicerKlein::App::Lan
