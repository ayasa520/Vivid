/* SPDX-License-Identifier: GPL-2.0-only */
#include "vivid_transition_effect.h"
#include "vivid_transition_gpu.h"
#include "vivid_screenshot.h"

#include <drm_fourcc.h>
#include <fcntl.h>
#include <gbm.h>
#include <linux/dma-buf.h>
#include <math.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

enum { WIDTH = 321, HEIGHT = 189 };

static gboolean
make_input(struct gbm_device* device, guint32 fourcc, VividProducerBufferSet* set)
{
    struct gbm_bo* bo = gbm_bo_create(device, WIDTH, HEIGHT, fourcc, GBM_BO_USE_LINEAR);
    if (!bo)
        return FALSE;
    guint32 stride;
    void* mapping;
    guint8* data = gbm_bo_map(bo, 0, 0, WIDTH, HEIGHT, GBM_BO_TRANSFER_WRITE, &stride, &mapping);
    if (!data) {
        gbm_bo_destroy(bo);
        return FALSE;
    }
    /* Identical bytes encode red in the outgoing ARGB image and blue in
     * the incoming ABGR image. The compositor must convert the first. */
    for (guint y = 0; y < HEIGHT; ++y) {
        guint32* row = (guint32*)(data + y * stride);
        for (guint x = 0; x < WIDTH; ++x)
            row[x] = 0xffff0000u;
    }
    gbm_bo_unmap(bo, mapping);
    const int fd = gbm_bo_get_fd(bo);
    if (fd < 0) {
        gbm_bo_destroy(bo);
        return FALSE;
    }
    const off_t size = lseek(fd, 0, SEEK_END);
    *set = (VividProducerBufferSet) {
        .width = WIDTH, .height = HEIGHT, .fourcc = fourcc,
        .modifier = gbm_bo_get_modifier(bo), .premultiplied = TRUE, .n_buffers = 1,
        .buffers = {{
            .size = size, .n_planes = 1,
            .planes = {{ fd, gbm_bo_get_stride(bo), gbm_bo_get_offset(bo, 0) }},
        }},
    };
    gbm_bo_destroy(bo);
    return size > 0 && set->modifier == DRM_FORMAT_MOD_LINEAR;
}

static void
check_pixel(guint32 color, gint effect, gint step, gint x, gint y)
{
    const guint32 red = 0xff0000ffu;
    const guint32 blue = 0xffff0000u;
    if (step != 1) {
        g_assert_cmphex(color, ==, step ? blue : red);
        return;
    }
    if (effect == VIVID_TRANSITION_FADE) {
        g_assert_cmphex(color & 0xff00ff00u, ==, 0xff000000u);
        g_assert_cmpint(ABS((gint)(color & 255) - 128), <=, 1);
        g_assert_cmpint(ABS((gint)((color >> 16) & 255) - 128), <=, 1);
        return;
    }

    /* At half time the moving edge passes through the center, except for
     * circles whose radius is half the distance from center to corner.
     * Use physical pixels so an oval on a wide screen fails the test. */
    const gint dx = x - WIDTH / 2;
    const gint dy = y - HEIGHT / 2;
    double distance;
    switch (effect) {
    case VIVID_TRANSITION_SLIDE_LEFT:  distance = dx; break;
    case VIVID_TRANSITION_SLIDE_RIGHT: distance = -dx; break;
    case VIVID_TRANSITION_SLIDE_UP:    distance = dy; break;
    case VIVID_TRANSITION_SLIDE_DOWN:  distance = -dy; break;
    case VIVID_TRANSITION_DIAGONAL:    distance = -dx - dy; break;
    case VIVID_TRANSITION_CIRCLE_OUT:
    case VIVID_TRANSITION_CIRCLE_IN:
        distance = hypot(WIDTH, HEIGHT) / 4 - hypot(dx, dy);
        if (effect == VIVID_TRANSITION_CIRCLE_IN)
            distance = -distance;
        break;
    default: g_assert_not_reached();
    }
    if (fabs(distance) > 2)
        g_assert_cmphex(color, ==, distance > 0 ? blue : red);
}

static gboolean
check_output(const VividProducerBuffer* buffer, gint effect, gint step)
{
    const VividProducerPlane* plane = &buffer->planes[0];
    guint8* data = mmap(NULL, buffer->size, PROT_READ, MAP_SHARED, plane->fd, 0);
    if (data == MAP_FAILED)
        return FALSE;
    struct dma_buf_sync sync = { .flags = DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ };
    if (ioctl(plane->fd, DMA_BUF_IOCTL_SYNC, &sync) < 0) {
        munmap(data, buffer->size);
        return FALSE;
    }
    for (guint y = 0; y < HEIGHT; ++y) {
        const guint32* row = (guint32*)(data + plane->offset + y * plane->stride);
        for (guint x = 0; x < WIDTH; ++x)
            check_pixel(row[x], effect, step, x, y);
    }
    sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
    g_assert_cmpint(ioctl(plane->fd, DMA_BUF_IOCTL_SYNC, &sync), ==, 0);
    munmap(data, buffer->size);
    return TRUE;
}

int
main(void)
{
    VividGpuDeviceList list;
    VividGpuDevice gpu;
    if (!vivid_gpu_devices_enumerate(&list) || !vivid_gpu_devices_resolve(&list, "auto", &gpu))
        return 77;
    const int fd = open(gpu.render_node, O_RDWR | O_CLOEXEC);
    if (fd < 0)
        return 77;

    struct gbm_device* device = gbm_create_device(fd);
    VividProducerBufferSet previous = {0}, current = {0}, output = {0};
    VividTransitionGpu* compositor = NULL;
    if (device && make_input(device, DRM_FORMAT_ARGB8888, &previous) &&
        make_input(device, DRM_FORMAT_ABGR8888, &current))
        compositor = vivid_transition_gpu_new(&gpu, &previous, &current, FALSE, &output);
    if (previous.n_buffers)
        close(previous.buffers[0].planes[0].fd);
    if (current.n_buffers)
        close(current.buffers[0].planes[0].fd);
    if (device)
        gbm_device_destroy(device);
    close(fd);
    if (!compositor)
        return 77;

    g_assert_cmpuint(output.n_buffers, ==, VIVID_PRODUCER_MAX_BUFFERS);
    g_assert_false(vivid_transition_gpu_submit(compositor, -1, 0, VIVID_TRANSITION_FADE, 0));
    for (gint effect = VIVID_TRANSITION_FADE; effect < VIVID_TRANSITION_RANDOM; ++effect) {
        for (gint step = 0; step <= 2; ++step) {
            /* A static wallpaper publishes one frame for the entire switch. */
            const gint input = effect == VIVID_TRANSITION_FADE && !step ? 0 : -1;
            g_assert_true(vivid_transition_gpu_submit(compositor, input, step, effect, step * 0.5f));
            gint status;
            while ((status = vivid_transition_gpu_poll(compositor)) == 0)
                g_usleep(100);
            g_assert_cmpint(status, ==, 1);
            if (!check_output(&output.buffers[step], effect, step)) {
                vivid_transition_gpu_free(compositor);
                return 77;
            }
            if (effect == VIVID_TRANSITION_DIAGONAL && step == 1) {
                /* The screenshot must remove row padding from the exact
                 * transition slot currently published on this odd-size output. */
                VividProducerBufferSet frame = output;
                frame.n_buffers = 1;
                frame.buffers[0] = output.buffers[step];
                g_autoptr(GError) error = NULL;
                VividScreenshotReader* reader = vivid_screenshot_reader_new();
                g_assert_true(vivid_screenshot_reader_prepare(reader, &gpu, frame.modifier, &error));
                g_autofree guint8* pixels = vivid_screenshot_read_pixels(reader, &frame, -1, &error);
                g_assert_no_error(error);
                g_assert_nonnull(pixels);
                for (guint y = 0; y < HEIGHT; ++y)
                    for (guint x = 0; x < WIDTH; ++x)
                        check_pixel(((guint32*)pixels)[y * WIDTH + x], effect, step, x, y);
                vivid_screenshot_reader_free(reader);
            }
        }
    }
    vivid_transition_gpu_free(compositor);
    return 0;
}
