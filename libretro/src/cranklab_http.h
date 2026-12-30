#ifndef CRANKLAB_HTTP_H
#define CRANKLAB_HTTP_H

#include <stddef.h>
#include <stdint.h>

int cranklab_http_request(const char *url, const char *post_data, const char *referer,
                          const char *cookie_jar, const char *out_file,
                          char **out_body, size_t *out_size,
                          volatile int *cancel_flag,
                          volatile uint64_t *received_bytes,
                          volatile uint64_t *total_bytes,
                          char *err_buf, size_t err_cap);

#endif
