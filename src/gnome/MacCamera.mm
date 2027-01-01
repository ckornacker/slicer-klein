// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "PrinterMonitor.hpp"
#import <VideoToolbox/VideoToolbox.h>
#include <mutex>
#include <string_view>
#include <vector>

namespace SlicerKlein::Gnome {
namespace {
// A private GtkMediaFile for the checked, non-seekable printer stream. Other
// GTK media users should never select this limited FLV reader.
struct MacCamera
{
    GtkMediaFile  parent;
    GCancellable* cancel;
    GdkTexture*   image;
};
using MacCameraClass = GtkMediaFileClass;

void paintable_init(GdkPaintableInterface* iface)
{
    iface->get_intrinsic_width = [](GdkPaintable* p) {
        auto image = reinterpret_cast<MacCamera*>(p)->image;
        return image ? gdk_texture_get_width(image) : 0;
    };
    iface->get_intrinsic_height = [](GdkPaintable* p) {
        auto image = reinterpret_cast<MacCamera*>(p)->image;
        return image ? gdk_texture_get_height(image) : 0;
    };
    iface->snapshot = [](GdkPaintable* p, GdkSnapshot* snapshot, double width, double height) {
        if (auto image = reinterpret_cast<MacCamera*>(p)->image)
            gdk_paintable_snapshot(GDK_PAINTABLE(image), snapshot, width, height);
    };
}
G_DEFINE_TYPE_WITH_CODE(MacCamera, mac_camera_file, GTK_TYPE_MEDIA_FILE, G_IMPLEMENT_INTERFACE(GDK_TYPE_PAINTABLE, paintable_init))

void check(bool valid)
{
    if (!valid)
        throw G_IO_ERROR_INVALID_DATA;
}

// FLV and AVC lengths and timestamps are big-endian, including 24-bit fields.
uint32_t number(std::string_view& bytes, size_t count)
{
    check(bytes.size() >= count);
    uint32_t value = 0;
    for (size_t i = 0; i < count; ++i)
        value = (value << 8) | uint8_t(bytes[i]);
    bytes.remove_prefix(count);
    return value;
}

struct Frame
{
    GBytes* pixels = nullptr;
    int     width, height;
    size_t  stride;
    gint64  timestamp = 0;

    void set_pixels(CVPixelBufferRef buffer)
    {
        width  = CVPixelBufferGetWidth(buffer);
        height = CVPixelBufferGetHeight(buffer);
        stride = CVPixelBufferGetBytesPerRow(buffer);
        if (!camera_size_supported(width, height) || CVPixelBufferGetPixelFormatType(buffer) != kCVPixelFormatType_32BGRA ||
            CVPixelBufferLockBaseAddress(buffer, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess)
            return;
        // Keep the buffer locked until GTK releases its last reference to the texture.
        pixels = g_bytes_new_with_free_func(
            CVPixelBufferGetBaseAddress(buffer), stride * height,
            [](gpointer data) {
                auto buffer = static_cast<CVPixelBufferRef>(data);
                CVPixelBufferUnlockBaseAddress(buffer, kCVPixelBufferLock_ReadOnly);
                CVPixelBufferRelease(buffer);
            },
            CVPixelBufferRetain(buffer));
    }
    ~Frame() { g_clear_pointer(&pixels, g_bytes_unref); }
};

// Only the latest decoded frame waits for the UI, even if the main loop is
// busy for several seconds. The worker never owns the player or its window.
struct Playback
{
    GWeakRef               player;
    std::mutex             mutex;
    std::unique_ptr<Frame> pending;

    explicit Playback(MacCamera* camera) { g_weak_ref_init(&player, camera); }
    ~Playback() { g_weak_ref_clear(&player); }

    static gboolean display(gpointer data)
    {
        auto task                        = G_TASK(data);
        auto self                        = static_cast<Playback*>(g_task_get_task_data(task));
        g_autoptr(GtkMediaStream) stream = GTK_MEDIA_STREAM(g_weak_ref_get(&self->player));
        if (!stream || g_cancellable_is_cancelled(g_task_get_cancellable(task)))
            return G_SOURCE_REMOVE;
        std::unique_ptr<Frame> frame;
        {
            std::lock_guard lock(self->mutex);
            frame = std::move(self->pending);
        }
        if (!frame)
            return G_SOURCE_REMOVE;
        auto camera    = reinterpret_cast<MacCamera*>(stream);
        auto paintable = GDK_PAINTABLE(stream);
        bool resize    = !camera->image || gdk_texture_get_width(camera->image) != frame->width ||
                      gdk_texture_get_height(camera->image) != frame->height;
        g_clear_object(&camera->image);
        camera->image = gdk_memory_texture_new(frame->width, frame->height, GDK_MEMORY_B8G8R8A8_PREMULTIPLIED, frame->pixels, frame->stride);
        if (!gtk_media_stream_is_prepared(stream))
            gtk_media_stream_stream_prepared(stream, false, true, false, 0);
        gtk_media_stream_update(stream, frame->timestamp);
        if (resize)
            gdk_paintable_invalidate_size(paintable);
        gdk_paintable_invalidate_contents(paintable);
        return G_SOURCE_REMOVE;
    }

    void post(GTask* task, std::unique_ptr<Frame> frame)
    {
        std::lock_guard lock(mutex);
        bool            queued = bool(pending);
        pending                = std::move(frame);
        if (!queued) {
            g_autoptr(GSource) source = g_idle_source_new();
            g_task_attach_source(task, source, display);
        }
    }
};

// The decoder and stream reads stay on one worker. Decode synchronously here
// so VideoToolbox is finished with the borrowed FLV bytes before the next read.
struct Decoder
{
    GTask*        task;
    GInputStream* input;
    GCancellable* cancel;
    std::string   storage;

    CMVideoFormatDescriptionRef format  = nullptr;
    VTDecompressionSessionRef   session = nullptr;
    std::string                 configuration;
    int                         length = 0;

    explicit Decoder(GTask* task) : task(task), input(G_INPUT_STREAM(g_task_get_source_object(task))), cancel(g_task_get_cancellable(task))
    {}
    ~Decoder() { reset(); }

    void reset()
    {
        if (session) {
            VTDecompressionSessionInvalidate(session);
            CFRelease(session);
            session = nullptr;
        }
        if (format) {
            CFRelease(format);
            format = nullptr;
        }
    }

    void configure(std::string_view bytes)
    {
        if (session && bytes == configuration)
            return;
        reset();
        configuration = bytes;
        check(number(bytes, 1) == 1);
        number(bytes, 3); // Profile, compatibility and level.
        length = 1 + (number(bytes, 1) & 3);
        check(length != 3);
        std::vector<const uint8_t*> sets;
        std::vector<size_t>         sizes;
        // The AVC configuration record lists SPS units first, then PPS units.
        for (int type : {7, 8}) {
            unsigned count = number(bytes, 1) & (type == 7 ? 31 : 255);
            check(count > 0);
            for (unsigned i = 0; i < count; ++i) {
                size_t size = number(bytes, 2);
                check(size && size <= bytes.size() && (bytes[0] & 31) == type);
                sets.push_back(reinterpret_cast<const uint8_t*>(bytes.data()));
                sizes.push_back(size);
                bytes.remove_prefix(size);
            }
        }
        check(!CMVideoFormatDescriptionCreateFromH264ParameterSets(nullptr, sets.size(), sets.data(), sizes.data(), length, &format));
        auto size = CMVideoFormatDescriptionGetDimensions(format);
        check(camera_size_supported(size.width, size.height));
        OSStatus status;
        @autoreleasepool {
            auto attrs = @{(__bridge NSString*) kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_32BGRA)};
            status     = VTDecompressionSessionCreate(nullptr, format, nullptr, (__bridge CFDictionaryRef) attrs, nullptr, &session);
        }
        if (status)
            throw G_IO_ERROR_NOT_SUPPORTED;
    }

    void decode(std::string_view bytes, int64_t dts, int64_t pts)
    {
        check(session && !bytes.empty());
        auto frame   = std::make_unique<Frame>();
        auto out     = frame.get();
        auto decoded = ^(OSStatus error, VTDecodeInfoFlags, CVImageBufferRef image, CMTime, CMTime) {
            if (!error && image)
                out->set_pixels(image);
        };
        CMBlockBufferRef block = nullptr;
        size_t           size  = bytes.size();
        check(!CMBlockBufferCreateWithMemoryBlock(nullptr, const_cast<char*>(bytes.data()), size, kCFAllocatorNull, nullptr, 0, size, 0,
                                                  &block));
        CMSampleTimingInfo timing{kCMTimeInvalid, CMTimeMake(pts, 1000), CMTimeMake(dts, 1000)};
        CMSampleBufferRef  sample = nullptr;
        auto               status = CMSampleBufferCreateReady(nullptr, block, format, 1, 1, &timing, 1, &size, &sample);
        CFRelease(block);
        check(!status);
        status = VTDecompressionSessionDecodeFrameWithOutputHandler(session, sample, 0, nullptr, decoded);
        CFRelease(sample);
        // A live stream can start between key frames or contain a damaged one.
        // VideoToolbox recovers at the next key frame. Until then no picture
        // arrives and the viewer's stall timer decides when to give up.
        if (status || !frame->pixels)
            return;
        // Show live video on arrival. Waiting for timestamps would keep any
        // video the camera buffered before the connection as a lasting delay.
        frame->timestamp = pts * 1000;
        static_cast<Playback*>(g_task_get_task_data(task))->post(task, std::move(frame));
    }

    std::string_view read(size_t size, bool allow_eof = false)
    {
        storage.resize(size);
        gsize done = 0;
        check(g_input_stream_read_all(input, storage.data(), size, &done, cancel, nullptr));
        if (allow_eof && !done)
            return {};
        check(done == size);
        return storage;
    }

    void run()
    {
        auto header = read(9);
        check(header.substr(0, 4) == "FLV\1");
        header.remove_prefix(5); // Signature, version and audio/video flags.
        auto offset = number(header, 4);
        check(offset >= 9 && offset <= 65536);
        if (offset > 9)
            read(offset - 9);
        auto first = read(4);
        check(number(first, 4) == 0);
        while (!g_cancellable_is_cancelled(cancel)) {
            auto tag = read(11, true);
            if (tag.empty())
                return;
            auto type = number(tag, 1);
            auto size = number(tag, 3);
            auto dts  = number(tag, 3);
            dts |= number(tag, 1) << 24;
            check(number(tag, 3) == 0 && size <= 4 * 1024 * 1024);
            auto payload = read(size + 4);
            auto trailer = payload.substr(size);
            check(number(trailer, 4) == 11 + size);
            auto bytes = payload.substr(0, size);
            if (type == 8 || type == 18) // Audio and script metadata.
                continue;
            check(type == 9 && bytes.size() >= 5);
            if ((number(bytes, 1) & 15) != 7)
                throw G_IO_ERROR_NOT_SUPPORTED;
            auto    packet      = number(bytes, 1);
            int32_t composition = int32_t(number(bytes, 3) ^ 0x800000) - 0x800000;
            switch (packet) {
            case 0: configure(bytes); break;
            case 1: decode(bytes, dts, int64_t(dts) + composition); break;
            case 2: break; // End of AVC sequence, not necessarily EOF.
            default: throw G_IO_ERROR_INVALID_DATA;
            }
        }
    }
};

void finished(GObject*, GAsyncResult* result, gpointer)
{
    auto task                        = G_TASK(result);
    auto playback                    = static_cast<Playback*>(g_task_get_task_data(task));
    g_autoptr(GtkMediaStream) stream = GTK_MEDIA_STREAM(g_weak_ref_get(&playback->player));
    if (!stream || g_cancellable_is_cancelled(g_task_get_cancellable(task)))
        return;
    // EOF can arrive before GTK dispatches the last queued frame.
    Playback::display(task);
    auto error = g_task_propagate_int(task, nullptr);
    if (gtk_media_stream_is_prepared(stream))
        gtk_media_stream_stream_ended(stream);
    else
        gtk_media_stream_error(stream, G_IO_ERROR, error, "Camera stream unavailable");
}

void mac_camera_file_init(MacCamera*) {}
void mac_camera_file_class_init(MacCameraClass* klass)
{
    klass->open                         = [](GtkMediaFile*) {};
    GTK_MEDIA_STREAM_CLASS(klass)->play = [](GtkMediaStream* stream) -> gboolean {
        auto camera = reinterpret_cast<MacCamera*>(stream);
        auto input  = gtk_media_file_get_input_stream(GTK_MEDIA_FILE(stream));
        if (!input || camera->cancel)
            return false;
        camera->cancel        = g_cancellable_new();
        g_autoptr(GTask) task = g_task_new(input, camera->cancel, finished, nullptr);
        g_task_set_task_data(task, new Playback(camera), [](gpointer data) { delete static_cast<Playback*>(data); });
        g_task_run_in_thread(task, [](GTask* task, gpointer, gpointer, GCancellable*) {
            try {
                Decoder(task).run();
                // EOF before the first frame means there was no usable video.
                g_task_return_int(task, G_IO_ERROR_INVALID_DATA);
            } catch (GIOErrorEnum error) {
                g_task_return_int(task, error);
            } catch (...) {
                g_task_return_int(task, G_IO_ERROR_FAILED);
            }
        });
        return true;
    };
    GTK_MEDIA_STREAM_CLASS(klass)->pause = [](GtkMediaStream* stream) {
        auto camera = reinterpret_cast<MacCamera*>(stream);
        g_cancellable_cancel(camera->cancel);
    };
    klass->close = [](GtkMediaFile* file) {
        auto camera = reinterpret_cast<MacCamera*>(file);
        g_cancellable_cancel(camera->cancel);
        g_clear_object(&camera->cancel);
        g_clear_object(&camera->image);
        if (gtk_media_stream_is_prepared(GTK_MEDIA_STREAM(file)))
            gtk_media_stream_stream_unprepared(GTK_MEDIA_STREAM(file));
    };
}
} // namespace

GtkMediaStream* mac_camera(GInputStream* input)
{
    auto player = GTK_MEDIA_FILE(g_object_new(mac_camera_file_get_type(), nullptr));
    gtk_media_file_set_input_stream(player, input);
    return GTK_MEDIA_STREAM(player);
}
} // namespace SlicerKlein::Gnome
