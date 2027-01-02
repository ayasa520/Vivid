#pragma once

#include <stdio.h>

#define vivid_client_log(...)                                              \
    do {                                                                   \
        fprintf(stderr, "vivid-" VIVID_CLIENT_NAME ": " __VA_ARGS__);      \
        fputc('\n', stderr);                                               \
    } while (0)

#define vivid_client_warn(...) vivid_client_log("warning: " __VA_ARGS__)
#define vivid_client_error(...) vivid_client_log("error: " __VA_ARGS__)
