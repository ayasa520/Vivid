#pragma once

#include <stddef.h>
#include <stdint.h>

void vivid_client_close_fd(int* fd);
void vivid_client_strlcpy(char* dest, const char* src, size_t dest_size);
const char* vivid_client_default_socket_path(char* buffer, size_t buffer_size);
uint64_t vivid_client_monotonic_usec(void);
