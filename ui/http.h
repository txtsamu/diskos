/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef HTTP_H
#define HTTP_H

#include <stddef.h>
#include <stdio.h>

int http_get(const char *url, char *buf, size_t cap, size_t *got, int *over, int timeout_ms);
long http_deadline_ms(long long cap);
int http_download(const char *url, FILE *out, long long cap, int timeout_ms,
                  int (*cancel)(void *ctx), void *cancel_ctx,
                  void (*progress)(void *ctx, long long bytes), void *progress_ctx);

#endif
