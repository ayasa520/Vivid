/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

#include <errno.h>
#include <linux/sync_file.h>
#include <poll.h>
#include <stdint.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>

/* A SYNC_FD export resets its Vulkan fence. The exported descriptor then
 * becomes the completion primitive for both GPU resource reuse and IPC.
 * A zero timeout is a nonblocking test, including on UI/render threads. */
static inline int64_t vivid_monotonic_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

/* A failed DMA fence also wakes poll with POLLIN. Inspect its aggregate
 * status before reading pixels or reusing GPU resources. Requesting zero
 * individual fence records needs no allocation, even for a merged fence.
 * Event loops that already observed readability can call this directly. */
static inline int vivid_sync_file_check_signaled(int fd)
{
    struct sync_file_info info;
    memset(&info, 0, sizeof(info));
    int rc;
    do {
        rc = ioctl(fd, SYNC_IOC_FILE_INFO, &info);
    } while (rc < 0 && errno == EINTR);
    if (rc < 0)
        return -errno;
    return info.status > 0 ? 0 : -EIO;
}

static inline int vivid_sync_file_wait(int fd, int64_t timeout_ns)
{
    if (fd < 0)
        return -EBADF;
    const int64_t deadline = timeout_ns > 0 ? vivid_monotonic_ns() + timeout_ns : 0;
    struct pollfd pfd = {fd, POLLIN, 0};
    for (;;) {
        const int timeout_ms = timeout_ns > 0 ? (int)((timeout_ns + 999999) / 1000000) : 0;
        const int rc = poll(&pfd, 1, timeout_ms);
        if (rc > 0)
            return pfd.revents == POLLIN ? vivid_sync_file_check_signaled(fd) : -EIO;
        if (rc == 0)
            return -ETIMEDOUT;
        if (errno != EINTR)
            return -errno;
        if (deadline)
            timeout_ns = deadline - vivid_monotonic_ns();
    }
}
