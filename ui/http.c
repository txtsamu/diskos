/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "http.h"
#include <curl/curl.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HTTP_DEFAULT_TIMEOUT_MS 60000L
#define HTTP_MIN_RATE_BPS 8192LL
#define HTTP_DEADLINE_MAX_MS 86400000L
#define HTTP_LOW_SPEED_BPS 1024L
#define HTTP_LOW_SPEED_TIME_S 60L

static pthread_once_t g_once = PTHREAD_ONCE_INIT;
static pthread_key_t g_key;
static pthread_mutex_t g_share_locks[CURL_LOCK_DATA_LAST];
static CURLSH *g_share;

static void share_lock(CURL *h, curl_lock_data d, curl_lock_access a, void *u){
    (void)h; (void)a; (void)u;
    if((unsigned)d < CURL_LOCK_DATA_LAST) pthread_mutex_lock(&g_share_locks[d]);
}
static void share_unlock(CURL *h, curl_lock_data d, curl_lock_access a, void *u){
    (void)h; (void)a; (void)u;
    if((unsigned)d < CURL_LOCK_DATA_LAST) pthread_mutex_unlock(&g_share_locks[d]);
}
static void handle_free(void *p){ if(p) curl_easy_cleanup((CURL *)p); }
static void global_init(void){
    curl_global_init(CURL_GLOBAL_DEFAULT);
    for(int i = 0; i < CURL_LOCK_DATA_LAST; i++) pthread_mutex_init(&g_share_locks[i], NULL);
    g_share = curl_share_init();
    if(g_share){
        curl_share_setopt(g_share, CURLSHOPT_LOCKFUNC, share_lock);
        curl_share_setopt(g_share, CURLSHOPT_UNLOCKFUNC, share_unlock);
        curl_share_setopt(g_share, CURLSHOPT_SHARE, CURL_LOCK_DATA_DNS);
        curl_share_setopt(g_share, CURLSHOPT_SHARE, CURL_LOCK_DATA_SSL_SESSION);
    }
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
long http_deadline_ms(long long cap){
    long long secs = cap > 0 ? cap / HTTP_MIN_RATE_BPS + HTTP_DEFAULT_TIMEOUT_MS / 1000 : HTTP_DEFAULT_TIMEOUT_MS / 1000;
    if(secs > HTTP_DEADLINE_MAX_MS / 1000) secs = HTTP_DEADLINE_MAX_MS / 1000;
    return (long)(secs * 1000);
}
static void common_opts(CURL *h, const char *url, long timeout_ms){
    long tmo = timeout_ms > 0 ? timeout_ms : HTTP_DEFAULT_TIMEOUT_MS;
    curl_easy_setopt(h, CURLOPT_URL, url);
    curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(h, CURLOPT_MAXREDIRS, 3L);
    curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT_MS, tmo < 8000 ? tmo : 8000L);
    curl_easy_setopt(h, CURLOPT_TIMEOUT_MS, tmo);
    if(g_share) curl_easy_setopt(h, CURLOPT_SHARE, g_share);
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
    dl_t d = { .f = out, .cap = cap, .cancel = cancel, .cancel_ctx = cancel_ctx,
               .progress = progress, .progress_ctx = progress_ctx };
    long tmo = timeout_ms > 0 ? (long)timeout_ms : http_deadline_ms(cap);
    common_opts(h, url, tmo);
    curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, dl_write);
    curl_easy_setopt(h, CURLOPT_WRITEDATA, &d);
    curl_easy_setopt(h, CURLOPT_XFERINFOFUNCTION, dl_xfer);
    curl_easy_setopt(h, CURLOPT_XFERINFODATA, &d);
    curl_easy_setopt(h, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(h, CURLOPT_LOW_SPEED_LIMIT, HTTP_LOW_SPEED_BPS);
    curl_easy_setopt(h, CURLOPT_LOW_SPEED_TIME, HTTP_LOW_SPEED_TIME_S);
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
