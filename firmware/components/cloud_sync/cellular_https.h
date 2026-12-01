#pragma once
#include <stddef.h>

// Returns NULL after a complete HTTP response, or a cloud diagnostic code.
const char *gw_cellular_https_post(const char *url, const char *authorization, const char *body,
                                  char *response, size_t capacity, int *status, int *retry_after);
