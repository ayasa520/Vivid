/* SPDX-License-Identifier: GPL-2.0-only */
#define _GNU_SOURCE
#include "vivid_screenshot.h"

#include <drm_fourcc.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <png.h>
#include <string.h>
#include <sys/eventfd.h>
#include <unistd.h>

static void
check_png(guint32 fourcc, gboolean premultiplied, guint8* pixels, const guint8* expected)
{
    VividProducerBufferSet image = {
        .width = 2, .height = 2, .fourcc = fourcc, .premultiplied = premultiplied,
    };
    g_autoptr(GError) error = NULL;
    const int fd = vivid_screenshot_encode_png(&image, pixels, &error);
    g_assert_no_error(error);
    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(fcntl(fd, F_GETFD) & FD_CLOEXEC, !=, 0);
    g_assert_cmpint(fcntl(fd, F_GETFL) & O_ACCMODE, ==, O_RDONLY);
    const int seals = F_SEAL_GROW | F_SEAL_SHRINK | F_SEAL_WRITE | F_SEAL_SEAL;
    const int actual_seals = fcntl(fd, F_GET_SEALS);
    g_assert_cmpint(actual_seals, >=, 0);
    g_assert_cmpint(actual_seals & seals, ==, seals);
    g_assert_cmpint(lseek(fd, 0, SEEK_CUR), ==, 0);

    FILE* source = fdopen(fd, "rb");
    g_assert_nonnull(source);
    png_image png = { .version = PNG_IMAGE_VERSION };
    g_assert_true(png_image_begin_read_from_stdio(&png, source));
    g_assert_cmpuint(png.width, ==, image.width);
    g_assert_cmpuint(png.height, ==, image.height);
    png.format = PNG_FORMAT_RGBA;
    guint8 decoded[16];
    g_assert_true(png_image_finish_read(&png, NULL, decoded, 0, NULL));
    g_assert_cmpmem(decoded, sizeof(decoded), expected, sizeof(decoded));
    png_image_free(&png);
    fclose(source);
}

static void
test_rgba(void)
{
    guint8 rgba[] = {
        20, 30, 40, 255, 150, 50, 20, 128,
        0, 255, 0, 255,  100, 70, 80, 0,
    };
    guint8 expected[sizeof(rgba)];
    memcpy(expected, rgba, sizeof(rgba));
    check_png(DRM_FORMAT_ABGR8888, FALSE, rgba, expected);
}

static void
test_premultiplied_bgra(void)
{
    guint8 bgra[] = {
        10, 25, 100, 128, 210, 120, 45, 255,
        20, 40, 0, 0,     0, 80, 64, 64,
    };
    const guint8 expected[] = {
        199, 50, 20, 128, 45, 120, 210, 255,
        0, 0, 0, 0,       255, 255, 0, 64,
    };
    check_png(DRM_FORMAT_ARGB8888, TRUE, bgra, expected);
}

static void
test_unreadable_frame(void)
{
    VividProducerBufferSet image = {
        .width = 2, .height = 2, .n_buffers = 1, .fourcc = DRM_FORMAT_NV12,
    };
    g_autoptr(GError) error = NULL;
    VividScreenshotReader* reader = vivid_screenshot_reader_new();
    g_assert_null(vivid_screenshot_read_pixels(reader, &image, -1, &error));
    g_assert_error(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
    g_clear_error(&error);

    /* A readable descriptor that is not a sync-file must never authorize
     * access to an image. It remains owned by the caller on failure. */
    image.fourcc = DRM_FORMAT_ABGR8888;
    const int fd = eventfd(1, EFD_CLOEXEC);
    g_assert_cmpint(fd, >=, 0);
    g_assert_null(vivid_screenshot_read_pixels(reader, &image, fd, &error));
    g_assert_nonnull(error);
    g_assert_cmpint(close(fd), ==, 0);
    vivid_screenshot_reader_free(reader);
}

int
main(int argc, char** argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/screenshot/rgba", test_rgba);
    g_test_add_func("/screenshot/premultiplied-bgra", test_premultiplied_bgra);
    g_test_add_func("/screenshot/unreadable-frame", test_unreadable_frame);
    return g_test_run();
}
