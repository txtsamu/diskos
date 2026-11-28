/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#include "sdio.h"
#include "sysconfig.h"
#include "http.h"
#include "md5.h"
#include <assert.h>
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#if !defined(NETART_DIR) || !defined(NETART_SD_ROOT)
#error "the Makefile points NETART_DIR and NETART_SD_ROOT at a temp dir"
#endif

int sd_io_begin(void){ return 1; }
void sd_io_end(void){}
int sd_write_begin(void){ return 1; }
void sd_write_end(void){}
int sysconfig_get(sc_col_t col){ (void)col; return 0; }
int http_get(const char *url, char *buf, size_t cap, size_t *got, int *over, int timeout_ms){
    (void)url; (void)buf; (void)cap; (void)got; (void)over; (void)timeout_ms;
    return -1;
}

#include "../netart.c"

static void clean(void){
    DIR *d = opendir(NETART_DIR);
    if(!d) return;
    struct dirent *e;
    while((e = readdir(d))){
        if(e->d_name[0] == '.') continue;
        char p[512]; snprintf(p, sizeof p, "%s/%s", NETART_DIR, e->d_name);
        unlink(p);
    }
    closedir(d);
}

static void put_file(const char *name, long long size, long long age){
    char p[512]; snprintf(p, sizeof p, "%s/%s", NETART_DIR, name);
    int fd = open(p, O_WRONLY|O_CREAT|O_TRUNC, 0600);
    assert(fd >= 0);
    if(size > 0) assert(ftruncate(fd, (off_t)size) == 0);
    close(fd);
    struct timespec ts[2];
    ts[0].tv_sec = ts[1].tv_sec = time(NULL) + (time_t)age;
    ts[0].tv_nsec = ts[1].tv_nsec = 0;
    assert(utimensat(AT_FDCWD, p, ts, 0) == 0);
}

static int exists(const char *name){
    char p[512]; snprintf(p, sizeof p, "%s/%s", NETART_DIR, name);
    return access(p, F_OK) == 0;
}

static void a_future_miss_stamp_is_expired(void){
    clean();
    put_file("aaa.none", 0, 3600);
    assert(!recent_miss("aaa"));
    put_file("bbb.none", 0, -(NETART_MISS_SECS + 60));
    assert(!recent_miss("bbb"));
    put_file("ccc.none", 0, -60);
    assert(recent_miss("ccc"));
}

static void prune_drops_future_and_expired_misses(void){
    clean();
    put_file("aaa.none", 0, 3600);
    put_file("bbb.none", 0, -(NETART_MISS_SECS + 60));
    put_file("ccc.none", 0, -60);
    prune();
    assert(!exists("aaa.none") && !exists("bbb.none") && exists("ccc.none"));
}

static void prune_deletes_a_future_dated_image_first(void){
    clean();
    put_file("aaa.jpg", 60LL*1024*1024, -(3600*24));
    put_file("bbb.jpg", 30LL*1024*1024, 3600);
    prune();
    assert(exists("aaa.jpg") && !exists("bbb.jpg"));
}

static void prune_never_deletes_a_recent_image(void){
    clean();
    put_file("fff.jpg", 40LL*1024*1024, -60);
    put_file("ggg.jpg", 40LL*1024*1024, -120);
    prune();
    assert(exists("fff.jpg") && exists("ggg.jpg"));
}

static void prune_sheds_the_oldest_image_until_under_quota(void){
    clean();
    put_file("hhh.jpg", 30LL*1024*1024, -(3600*24*3));
    put_file("iii.jpg", 30LL*1024*1024, -(3600*24*2));
    put_file("jjj.jpg", 30LL*1024*1024, -(3600*24));
    prune();
    assert(!exists("hhh.jpg") && exists("iii.jpg") && exists("jjj.jpg"));
}

static void small_negative_skew_is_treated_as_fresh(void){
    clean();
    put_file("skew.none", 0, 5);
    assert(recent_miss("skew"));
    put_file("fresh.jpg", 40LL*1024*1024, 5);
    put_file("old.jpg", 40LL*1024*1024, -(3600*24*2));
    prune();
    assert(exists("skew.none") && exists("fresh.jpg") && !exists("old.jpg"));
}

int main(void){
    assert(mkdir(NETART_SD_ROOT, 0755) == 0 || access(NETART_SD_ROOT, F_OK) == 0);
    assert(mkdir(NETART_DIR, 0755) == 0 || access(NETART_DIR, F_OK) == 0);
    a_future_miss_stamp_is_expired();
    prune_drops_future_and_expired_misses();
    prune_deletes_a_future_dated_image_first();
    prune_never_deletes_a_recent_image();
    prune_sheds_the_oldest_image_until_under_quota();
    small_negative_skew_is_treated_as_fresh();
    clean();
    puts("ok");
    return 0;
}
