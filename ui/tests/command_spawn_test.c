/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#define _GNU_SOURCE
#include "command_spawn.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/wait.h>

static int fails = 0;
#define CHECK(c,m) do{ if(!(c)){ printf("  FAIL: %s\n", m); fails++; } }while(0)

static long long now_ms(void){
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static void exit_codes(void){
    char *ok[]  = { "/bin/sh", "-c", "exit 0", NULL };
    char *bad[] = { "/bin/sh", "-c", "exit 3", NULL };
    CHECK(command_run(ok, 2000) == 0, "exit 0 is success");
    CHECK(command_run(bad, 2000) == -1, "exit 3 is failure");
    CHECK(command_wait(ok, 2000) == 0, "command_wait maps exit 0 to 0");
    CHECK(command_wait(bad, 2000) == -1, "command_wait maps exit 3 to -1");
}

static void capture(void){
    char buf[32];
    size_t len = 99;
    int truncated = 99;
    int rc = command_capture_shell("printf 'hello'", buf, sizeof buf, &len, &truncated, 2000);
    CHECK(rc == 0 && len == 5 && truncated == 0 && !strcmp(buf, "hello"), "captures stdout");

    char small[4];
    len = 0;
    truncated = 0;
    command_capture_shell("printf 'abcdefgh'", small, sizeof small, &len, &truncated, 2000);
    CHECK(len == 3 && truncated == 1 && !strcmp(small, "abc"), "reports a small buffer as truncated");

    len = 0;
    truncated = 0;
    command_capture_shell("printf 'abc'", small, sizeof small, &len, &truncated, 2000);
    CHECK(len == 3 && truncated == 0 && !strcmp(small, "abc"), "an exact fit is not truncated");

    len = 0;
    truncated = 0;
    command_capture_shell("printf 'abc'; sleep 0.05; printf 'd'", small, sizeof small, &len, &truncated, 2000);
    CHECK(len == 3 && truncated == 1 && !strcmp(small, "abc"), "delayed extra byte after exact fill is truncated");

    char tiny[1];
    len = 9;
    truncated = 9;
    rc = command_capture_shell("true", tiny, sizeof tiny, &len, &truncated, 2000);
    CHECK(rc == 0 && len == 0 && truncated == 0 && tiny[0] == 0, "cap 1 with empty output is not truncated");

    char none[8];
    len = 0;
    truncated = 0;
    rc = command_capture_shell("exit 4", none, sizeof none, &len, &truncated, 2000);
    CHECK(rc == 4 && len == 0 && truncated == 0, "capture returns the exit code");

    command_child_t ch;
    char async[16];
    char *ha[] = { "/bin/sh", "-c", "printf 'async'", NULL };
    CHECK(command_child_start(&ch, ha, async, sizeof async) == 0, "async capture start");
    for(int i = 0; i < 200 && command_child_poll(&ch) == 0; i++) usleep(10000);
    CHECK(command_child_exit(&ch) == 0, "async child exits clean");
    CHECK(command_child_len(&ch) == 5 && !strcmp(async, "async"), "async handle reports its output");
    CHECK(command_child_truncated(&ch) == 0, "async handle is not truncated");
}

static void timeout_kills(void){
    char *a[] = { "/bin/sh", "-c", "sleep 30", NULL };
    long long t0 = now_ms();
    int rc = command_run(a, 200);
    long long dt = now_ms() - t0;
    CHECK(rc == -1, "a timed out run fails");
    CHECK(dt < 2000, "a timed out run returns within 2 s");

    char buf[16];
    size_t len = 9;
    int truncated = 9;
    t0 = now_ms();
    rc = command_capture_shell("sleep 30", buf, sizeof buf, &len, &truncated, 200);
    dt = now_ms() - t0;
    CHECK(rc == -1 && len == 0, "a timed out capture fails with no output");
    CHECK(dt < 2000, "a timed out capture returns within 2 s");

    len = 0;
    truncated = 0;
    t0 = now_ms();
    rc = command_capture_shell("sleep 5 & printf 'bg'", buf, sizeof buf, &len, &truncated, 2000);
    dt = now_ms() - t0;
    CHECK(rc == 0 && len == 2 && !strcmp(buf, "bg"), "a background grandchild does not hide the output");
    CHECK(dt < 2000, "a background grandchild holding stdout does not block capture");
}

static void abort_process_group(void){
    command_child_t ch;
    char *a[] = { "/bin/sh", "-c", "sleep 30 & sleep 30; wait", NULL };
    CHECK(command_child_start(&ch, a, NULL, 0) == 0, "async group start");
    CHECK(ch.pid > 0, "async group has a child");
    CHECK(command_child_poll(&ch) == 0, "async group child is running");
    long long t0 = now_ms();
    command_child_abort(&ch);
    long long dt = now_ms() - t0;
    CHECK(dt < 1000, "abort does not block");
    CHECK(command_child_poll(&ch) == 1, "an aborted child is done");
    CHECK(command_child_exit(&ch) == -1, "an aborted child has no clean exit");
    for(int i = 0; i < 40 && kill(ch.pid, 0) == 0; i++){
        command_reap_sweep();
        usleep(10000);
    }
    errno = 0;
    CHECK(kill(ch.pid, 0) == -1 && errno == ESRCH, "an aborted group leaves no zombie");
}

static void reap_table_capacity(void){
    command_reap_sweep();
    pid_t pids[24];
    int n = 0;
    char *a[] = { "/bin/sleep", "30", NULL };
    for(; n < 24; n++){
        pid_t pid = 0;
        if(command_spawn(&pid, a) != 0) break;
        if(!command_reap_add(pid)){ command_abort(pid); break; }
        pids[n] = pid;
    }
    CHECK(n >= 20, "the shared reaper holds more than 16 entries");
    for(int i = 0; i < n; i++) command_abort(pids[i]);
    int gone = 0;
    for(int i = 0; i < 400 && gone < n; i++){
        command_reap_sweep();
        gone = 0;
        for(int j = 0; j < n; j++){ errno = 0; if(kill(pids[j], 0) == -1 && errno == ESRCH) gone++; }
        if(gone < n) usleep(10000);
    }
    CHECK(gone == n, "every aborted child in the table is reaped");
}

static void reaper_collects(void){
    command_reap_sweep();
    CHECK(command_reap_free() >= 1, "the shared reaper has a free slot");
    pid_t pid = 0;
    char *a[] = { "/bin/sh", "-c", "exit 0", NULL };
    CHECK(command_spawn(&pid, a) == 0 && pid > 0, "spawn a child for the reaper");
    usleep(200000);
    CHECK(kill(pid, 0) == 0, "the exited child waits as a zombie");
    CHECK(command_reap_add(pid) == 1, "the pid enters the shared reaper");
    command_reap_sweep();
    errno = 0;
    CHECK(kill(pid, 0) == -1 && errno == ESRCH, "the shared sweep reaps the zombie");
}

static void fd_hygiene(void){
    int extra[6];
    for(int i = 0; i < 6; i++) extra[i] = open("/dev/null", O_RDONLY);
    char buf[128];
    size_t len = 0;
    int truncated = 0;
    int rc = command_capture_shell("for n in 3 4 5 6 7 8 9 10 11 12; do [ -e /proc/self/fd/$n ] && printf '%s ' $n; done; "
                                   "printf '|'; read x; echo rc=$?",
                                   buf, sizeof buf, &len, &truncated, 2000);
    for(int i = 0; i < 6; i++) if(extra[i] >= 0) close(extra[i]);
    CHECK(rc == 0, "the fd probe child exits clean");
    CHECK(buf[0] == '|', "a capture child sees no inherited descriptors");
    CHECK(strstr(buf, "|rc=1") != NULL, "a capture child reads stdin from /dev/null");

    int p[2];
    CHECK(pipe(p) == 0, "probe pipe");
    int pass = open("/dev/null", O_RDONLY);
    pid_t pid = 0;
    char *a[] = { "/bin/sh", "-c", "for n in 3 4 5 6 7 8; do [ -e /proc/self/fd/$n ] && printf '%s ' $n; done", NULL };
    CHECK(command_spawn_io(&pid, a, p[1], pass) == 0, "spawn with an extra fd");
    close(p[1]);
    if(pass >= 0) close(pass);
    char out[64];
    size_t n = 0;
    while(n < sizeof out - 1){
        ssize_t r = read(p[0], out + n, sizeof out - 1 - n);
        if(r > 0){ n += (size_t)r; continue; }
        if(r < 0 && errno == EINTR) continue;
        break;
    }
    out[n] = 0;
    close(p[0]);
    for(int i = 0; i < 200 && command_poll(pid, NULL) == 0; i++) usleep(10000);
    CHECK(!strcmp(out, "3 "), "the extra descriptor is fd 3 and nothing else");
}

static void lifetime(void){
    pid_t pid = 0;
    char *ok[] = { "/bin/sh", "-c", "exit 7", NULL };
    CHECK(command_spawn_lifetime(&pid, ok) == 0 && pid > 0, "lifetime spawn starts a child");
    int status = 0, reaped = 0;
    for(int i = 0; i < 200; i++){
        if(command_poll(pid, &status) == 1){ reaped = 1; break; }
        usleep(10000);
    }
    CHECK(reaped && WIFEXITED(status) && WEXITSTATUS(status) == 7,
          "lifetime child keeps its own exit code");

    char *hang[] = { "/bin/sh", "-c", "sleep 30", NULL };
    pid = 0;
    CHECK(command_spawn_lifetime(&pid, hang) == 0 && pid > 0, "lifetime spawn starts a sleeper");
    command_abort(pid);
    int gone = 0;
    for(int i = 0; i < 100 && !gone; i++){
        command_reap_sweep();
        gone = kill(pid, 0) != 0 && errno == ESRCH;
        if(!gone) usleep(10000);
    }
    CHECK(gone, "aborting a lifetime child leaves no process");

    pid_t rel_pid = 0;
    char *rel[] = { "wpa_cli", "-i", "wlan0", NULL };
    CHECK(command_spawn_lifetime(&rel_pid, rel) == 0 && rel_pid > 0, "lifetime spawn starts a bare-name child");
    int rel_status = 0, rel_reaped = 0;
    for(int i = 0; i < 200; i++){
        if(command_poll(rel_pid, &rel_status) == 1){ rel_reaped = 1; break; }
        usleep(10000);
    }
    CHECK(rel_reaped && WIFEXITED(rel_status) && WEXITSTATUS(rel_status) == 127,
          "a bare program name without a slash is rejected with 127");
}

int main(void){
    exit_codes();
    capture();
    timeout_kills();
    abort_process_group();
    reaper_collects();
    reap_table_capacity();
    fd_hygiene();
    lifetime();
    if(fails){ printf("FAIL (%d failures)\n", fails); return 1; }
    puts("PASS (0 failures)");
    return 0;
}
