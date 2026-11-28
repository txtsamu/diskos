/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "http.h"
#include <curl/curl.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static pthread_once_t g_once = PTHREAD_ONCE_INIT;
static pthread_key_t g_key;

static void handle_free(void *p){ if(p) curl_easy_cleanup((CURL *)p); }
static void global_init(void){
    curl_global_init(CURL_GLOBAL_DEFAULT);
    pthread_key_create(&g_key, handle_free);
}
static CURL *handle_get(void){
    pthread_once(&g_once, global_init);
    CURL *h = pthread_getspecific(g_key);
    if(!h){
        h = curl_easy_init();
        if(h) pthread_setspecific(g_key, h);
    }
    return h;
}
static void common_opts(CURL *h, const char *url, int timeout_ms){
    curl_easy_setopt(h, CURLOPT_URL, url);
    curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(h, CURLOPT_MAXREDIRS, 3L);
    curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT_MS, (long)(timeout_ms > 0 && timeout_ms < 8000 ? timeout_ms : 8000));
    if(timeout_ms > 0) curl_easy_setopt(h, CURLOPT_TIMEOUT_MS, (long)timeout_ms);
    curl_easy_setopt(h, CURLOPT_CAINFO, "/etc/ssl/certs/ca-certificates.crt");
    curl_easy_setopt(h, CURLOPT_USERAGENT, "diskOS/1.2.1");
    curl_easy_setopt(h, CURLOPT_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(h, CURLOPT_REDIR_PROTOCOLS_STR, "http,https");
}

typedef struct {
    char *buf;
    size_t cap, got;
    int over;
} sink_t;

static size_t sink_write(char *p, size_t sz, size_t n, void *u){
    sink_t *s = u;
    size_t len = sz * n;
    if(s->got + len >= s->cap){
        size_t room = s->cap > 0 ? s->cap - 1 - s->got : 0;
        if(room) memcpy(s->buf + s->got, p, room);
        s->got += room;
        s->over = 1;
        return 0;
    }
    memcpy(s->buf + s->got, p, len);
    s->got += len;
    return len;
}

int http_get(const char *url, char *buf, size_t cap, size_t *got, int *over, int timeout_ms){
    if(got) *got = 0;
    if(over) *over = 0;
    if(!url || !buf || cap < 1) return -1;
    buf[0] = 0;
    CURL *h = handle_get();
    if(!h) return -1;
    curl_easy_reset(h);
    common_opts(h, url, timeout_ms);
    sink_t s = { .buf = buf, .cap = cap };
    curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, sink_write);
    curl_easy_setopt(h, CURLOPT_WRITEDATA, &s);
    CURLcode rc = curl_easy_perform(h);
    long code = 0;
    curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &code);
    buf[s.got] = 0;
    if(got) *got = s.got;
    if(over) *over = s.over;
    if(code < 200 || code >= 300) return -1;
    if(rc == CURLE_WRITE_ERROR && s.over) return 0;
    if(rc != CURLE_OK) return -1;
    return 0;
}

typedef struct {
    FILE *f;
    long long total, cap;
    int big, io;
    int (*cancel)(void *ctx);
    void *cancel_ctx;
    void (*progress)(void *ctx, long long bytes);
    void *progress_ctx;
} dl_t;

static size_t dl_write(char *p, size_t sz, size_t n, void *u){
    dl_t *d = u;
    size_t len = sz * n;
    if(d->cap > 0 && d->total + (long long)len > d->cap){ d->big = 1; return 0; }
    if(fwrite(p, 1, len, d->f) != len){ d->io = 1; return 0; }
    d->total += (long long)len;
    return len;
}
static int dl_xfer(void *u, curl_off_t dltotal, curl_off_t dlnow, curl_off_t ultotal, curl_off_t ulnow){
    (void)dltotal; (void)ultotal; (void)ulnow;
    dl_t *d = u;
    if(d->cancel && d->cancel(d->cancel_ctx)) return 1;
    if(d->cap > 0 && dlnow > d->cap){ d->big = 1; return 1; }
    if(d->progress) d->progress(d->progress_ctx, (long long)dlnow);
    return 0;
}

int http_download(const char *url, FILE *out, long long cap, int timeout_ms,
                  int (*cancel)(void *ctx), void *cancel_ctx,
                  void (*progress)(void *ctx, long long bytes), void *progress_ctx){
    if(!url || !out) return -1;
    CURL *h = handle_get();
    if(!h) return -1;
    curl_easy_reset(h);
    common_opts(h, url, timeout_ms);
    dl_t d = { .f = out, .cap = cap, .cancel = cancel, .cancel_ctx = cancel_ctx,
               .progress = progress, .progress_ctx = progress_ctx };
    curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, dl_write);
    curl_easy_setopt(h, CURLOPT_WRITEDATA, &d);
    curl_easy_setopt(h, CURLOPT_XFERINFOFUNCTION, dl_xfer);
    curl_easy_setopt(h, CURLOPT_XFERINFODATA, &d);
    curl_easy_setopt(h, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(h, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(h, CURLOPT_LOW_SPEED_TIME, 30L);
    CURLcode rc = curl_easy_perform(h);
    long code = 0;
    curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &code);
    if(d.io) return -1;
    if(d.big) return -2;
    if(d.cancel && d.cancel(d.cancel_ctx)) return -3;
    if(rc != CURLE_OK || code < 200 || code >= 300) return -1;
    if(cap > 0 && d.total > cap) return -2;
    return d.total > 0 ? 0 : -1;
}
