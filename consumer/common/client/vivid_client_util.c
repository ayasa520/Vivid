#define _GNU_SOURCE

#include "vivid_client_util.h"

#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

void
vivid_client_close_fd(int* fd)
{
    if (!fd || *fd < 0)
        return;
    close(*fd);
    *fd = -1;
}

void
vivid_client_strlcpy(char* dest, const char* src, size_t dest_size)
{
    if (!dest || dest_size == 0)
        return;
    if (!src) {
        dest[0] = '\0';
        return;
    }
    size_t i = 0;
    for (; i + 1 < dest_size && src[i]; i++)
        dest[i] = src[i];
    dest[i] = '\0';
}

const char*
vivid_client_default_socket_path(char* buffer, size_t buffer_size)
{
    const char* override = getenv("VIVID_DISPLAY_SOCKET");
    if (override && override[0]) {
        vivid_client_strlcpy(buffer, override, buffer_size);
        return buffer;
    }

    const char* runtime = getenv("XDG_RUNTIME_DIR");
    if (!runtime || !runtime[0])
        runtime = "/tmp";
    snprintf(buffer, buffer_size, "%s/vivid/display-v1.sock", runtime);
    return buffer;
}

uint64_t
vivid_client_monotonic_usec(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 0;
    return (uint64_t)ts.tv_sec * 1000000ull + (uint64_t)ts.tv_nsec / 1000ull;
}
