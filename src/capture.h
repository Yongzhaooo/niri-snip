// Screen capture over the daemon's own Wayland connection (wlr-screencopy).
// The shared-memory buffer is kept between captures: allocating and faulting in a 4K buffer
// on every key press would cost more than the copy itself.
#pragma once
#include "screencopy.h"
#include "util.h"
#include <QtGui>
#include <fcntl.h>
#include <poll.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>

class Capture {
    struct Output {
        wl_output *output;
        uint32_t id;
        QByteArray name;
        int transform = 0;
    };
    // Frame state: 0 waiting, 1 buffer parameters known, 2 done, -1 failed.
    enum State { Waiting = 0, Parameters = 1, Done = 2, Failed = -1 };

    wl_display *display = nullptr;
    wl_shm *shm = nullptr;
    zwlr_screencopy_manager_v1 *manager = nullptr;
    QList<Output *> outputs;
    wl_buffer *buffer = nullptr;
    void *memory = nullptr;
    size_t length = 0;
    uint32_t format = 0, width = 0, height = 0, stride = 0;             // what the compositor asked for
    uint32_t bufFormat = 0, bufWidth = 0, bufHeight = 0, bufStride = 0; // what the buffer was made for
    uint32_t flags = 0;
    int state = Waiting;

    static void onGlobal(void *data, wl_registry *registry, uint32_t id, const char *interface, uint32_t version) {
        auto self = static_cast<Capture *>(data);
        if (!strcmp(interface, "wl_shm")) {
            self->shm = (wl_shm *)wl_registry_bind(registry, id, &wl_shm_interface, 1);
        } else if (!strcmp(interface, zwlr_screencopy_manager_v1_interface.name)) {
            self->manager = (zwlr_screencopy_manager_v1 *)wl_registry_bind(
                registry, id, &zwlr_screencopy_manager_v1_interface, qMin(version, 3u));
        } else if (!strcmp(interface, "wl_output") && version >= 4) {
            auto out = new Output{(wl_output *)wl_registry_bind(registry, id, &wl_output_interface, 4), id, {}};
            static const wl_output_listener listener = {
                [](void *p, wl_output *, int32_t, int32_t, int32_t, int32_t, int32_t, const char *, const char *,
                   int32_t transform) { static_cast<Output *>(p)->transform = transform; },
                [](void *, wl_output *, uint32_t, int32_t, int32_t, int32_t) {},
                [](void *, wl_output *) {},
                [](void *, wl_output *, int32_t) {},
                [](void *p, wl_output *, const char *name) { static_cast<Output *>(p)->name = name; },
                [](void *, wl_output *, const char *) {}};
            wl_output_add_listener(out->output, &listener, out);
            self->outputs << out;
        }
    }
    static void onGlobalRemove(void *data, wl_registry *, uint32_t id) {
        auto self = static_cast<Capture *>(data);
        for (auto out : std::as_const(self->outputs))
            if (out->id == id) {
                wl_output_destroy(out->output);
                self->outputs.removeOne(out);
                delete out;
                return;
            }
    }

    // One blocking dispatch with a timeout, so a stuck compositor cannot hang the daemon.
    bool pump(int timeoutMs) {
        while (wl_display_prepare_read(display)) {
            if (wl_display_dispatch_pending(display) < 0)
                return false;
            if (state == Done || state == Failed)
                return true;
        }
        wl_display_flush(display);
        pollfd pfd{wl_display_get_fd(display), POLLIN, 0};
        if (poll(&pfd, 1, timeoutMs) <= 0) {
            wl_display_cancel_read(display);
            return false;
        }
        return wl_display_read_events(display) >= 0 && wl_display_dispatch_pending(display) >= 0;
    }

    void ensureBuffer() {
        if (buffer && bufFormat == format && bufWidth == width && bufHeight == height && bufStride == stride)
            return;
        if (buffer) {
            wl_buffer_destroy(buffer);
            munmap(memory, length);
        }
        length = size_t(stride) * height;
        int fd = memfd_create("niri-snipd", MFD_CLOEXEC);
        if (fd < 0 || ftruncate(fd, length))
            qFatal("no memory for the screen buffer");
        // MAP_POPULATE: fault the pages in now, not while the compositor is copying into them.
        memory = mmap(nullptr, length, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_POPULATE, fd, 0);
        wl_shm_pool *pool = wl_shm_create_pool(shm, fd, length);
        buffer = wl_shm_pool_create_buffer(pool, 0, width, height, stride, format);
        wl_shm_pool_destroy(pool);
        close(fd);
        bufFormat = format;
        bufWidth = width;
        bufHeight = height;
        bufStride = stride;
    }

  public:
    bool init() {
        if (!(display = wl_display_connect(nullptr)))
            return false;
        static const wl_registry_listener listener = {onGlobal, onGlobalRemove};
        wl_registry_add_listener(wl_display_get_registry(display), &listener, this);
        wl_display_roundtrip(display);
        wl_display_roundtrip(display); // the outputs announce their name and transform after binding
        return shm && manager;
    }

    // Captures one output (the one called `name`, else any) as a Format_RGB32 image in the
    // orientation the user sees. In the common case (no flip, no rotation) the image points
    // straight into the shared buffer instead of copying 30+ MB: it stays valid only until the
    // next grab(), so callers must copy whatever they keep (the selection code does).
    QImage grab(const QString &name) {
        wl_display_roundtrip(display); // notice hot-plugged outputs
        Output *chosen = nullptr;
        for (auto out : std::as_const(outputs))
            if (!chosen || out->name == name.toUtf8())
                chosen = out;
        if (!chosen)
            return {};
        state = Waiting;
        flags = 0;
        auto frame = zwlr_screencopy_manager_v1_capture_output(manager, 0, chosen->output);
        static const zwlr_screencopy_frame_v1_listener listener = {
            [](void *d, zwlr_screencopy_frame_v1 *, uint32_t f, uint32_t w, uint32_t h, uint32_t s) {
                auto c = static_cast<Capture *>(d);
                c->format = f;
                c->width = w;
                c->height = h;
                c->stride = s;
            },
            [](void *d, zwlr_screencopy_frame_v1 *, uint32_t v) { static_cast<Capture *>(d)->flags = v; },
            [](void *d, zwlr_screencopy_frame_v1 *, uint32_t, uint32_t, uint32_t) {
                static_cast<Capture *>(d)->state = Done;
            },
            [](void *d, zwlr_screencopy_frame_v1 *) { static_cast<Capture *>(d)->state = Failed; },
            [](void *, zwlr_screencopy_frame_v1 *, uint32_t, uint32_t, uint32_t, uint32_t) {},
            [](void *, zwlr_screencopy_frame_v1 *, uint32_t, uint32_t, uint32_t) {},
            [](void *d, zwlr_screencopy_frame_v1 *) { static_cast<Capture *>(d)->state = Parameters; }};
        zwlr_screencopy_frame_v1_add_listener(frame, &listener, this);
        while (state == Waiting && pump(1000)) {
        }
        if (state == Parameters) {
            ensureBuffer();
            zwlr_screencopy_frame_v1_copy(frame, buffer);
            while (state == Parameters && pump(1000)) {
            }
        }
        zwlr_screencopy_frame_v1_destroy(frame);
        wl_display_flush(display);
        if (state != Done)
            return {};

        const bool rgb = format == WL_SHM_FORMAT_XRGB8888 || format == WL_SHM_FORMAT_ARGB8888;
        QImage image((uchar *)memory, width, height, stride, rgb ? QImage::Format_RGB32 : QImage::Format_RGBX8888);
        if (!rgb)
            image = image.convertToFormat(QImage::Format_RGB32);
        if (flags & ZWLR_SCREENCOPY_FRAME_V1_FLAGS_Y_INVERT)
            image = image.flipped(Qt::Vertical);
        // Undo the output transform so that the picture matches what is on the screen.
        if (chosen->transform & 3)
            image = image.transformed(QTransform().rotate(90 * (chosen->transform & 3)));
        if (chosen->transform & 4)
            image = image.flipped(Qt::Horizontal);
        if (image.format() != QImage::Format_RGB32)
            image = image.convertToFormat(QImage::Format_RGB32);
        return image;
    }
};
