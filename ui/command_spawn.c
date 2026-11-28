/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "command_spawn.h"
#include <spawn.h>
#include <signal.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/wait.h>
#include <errno.h>
#include <time.h>
#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <pthread.h>
#include <poll.h>
#include <sys/prctl.h>
extern char **environ;

#define COMMAND_REAP_MAX 32
#define COMMAND_REAP_WAIT_MS 200

static pid_t g_reap[COMMAND_REAP_MAX];
static pthread_mutex_t g_reap_mu = PTHREAD_MUTEX_INITIALIZER;
static volatile sig_atomic_t g_run_pgid;
static volatile sig_atomic_t g_run_pid;

static long long now_ms(void){ struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000; }

static int spawn_at(pid_t *pid, char *const argv[], int out_fd, int err_fd, int pass_fd){
    posix_spawn_file_actions_t fa;
    posix_spawnattr_t at;
    int rc = posix_spawn_file_actions_init(&fa);
    if(rc) return rc;
    rc = posix_spawnattr_init(&at);
    if(rc){ posix_spawn_file_actions_destroy(&fa); return rc; }
    rc = posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
    if(!rc && out_fd >= 0) rc = posix_spawn_file_actions_adddup2(&fa, out_fd, 1);
    if(!rc && err_fd >= 0) rc = posix_spawn_file_actions_adddup2(&fa, err_fd, 2);
    if(!rc && pass_fd >= 0){
        if(pass_fd == 3){
            rc = posix_spawn_file_actions_adddup2(&fa, 3, 255);
            if(!rc) rc = posix_spawn_file_actions_adddup2(&fa, 255, 3);
        } else rc = posix_spawn_file_actions_adddup2(&fa, pass_fd, 3);
    }
    for(int fd = pass_fd >= 0 ? 4 : 3; fd < 256 && !rc; fd++) rc = posix_spawn_file_actions_addclose(&fa, fd);
    DIR *d = opendir("/proc/self/fd");
    if(d){
        struct dirent *e;
        while(!rc && (e = readdir(d))){
            char *end;
            long fd = strtol(e->d_name, &end, 10);
            if(!*end && fd >= 256 && fd != dirfd(d)) rc = posix_spawn_file_actions_addclose(&fa, (int)fd);
        }
        closedir(d);
    }
    sigset_t mask;
    sigemptyset(&mask);
    if(!rc) rc = posix_spawnattr_setsigmask(&at, &mask);
    if(!rc) rc = posix_spawnattr_setpgroup(&at, 0);
    if(!rc) rc = posix_spawnattr_setflags(&at, POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_SETSIGMASK);
    if(!rc) rc = posix_spawnp(pid, argv[0], &fa, &at, argv, environ);
    posix_spawnattr_destroy(&at);
    posix_spawn_file_actions_destroy(&fa);
    return rc;
}

int command_spawn(pid_t *pid, char *const argv[]){ return spawn_at(pid, argv, -1, -1, -1); }
int command_spawn_io(pid_t *pid, char *const argv[], int out_fd, int pass_fd){ return spawn_at(pid, argv, out_fd, -1, pass_fd); }

int command_spawn_lifetime(pid_t *pid, char *const argv[]){
    pid_t owner = getpid();
    pid_t p = fork();
    if(p < 0) return errno;
    if(p == 0){
        if(prctl(PR_SET_PDEATHSIG, SIGTERM) || getppid() != owner) _exit(127);
        setpgid(0, 0);
        int fd = open("/dev/null", O_RDWR);
        if(fd >= 0){ dup2(fd, 0); dup2(fd, 1); dup2(fd, 2); if(fd > 2) close(fd); }
        for(int x = 3; x < 1024; x++) close(x);
        if(!strchr(argv[0], '/')) _exit(127);
        execv(argv[0], argv);
        _exit(127);
    }
    setpgid(p, p);
    if(pid) *pid = p;
    return 0;
}

static int reap_once(pid_t pid){
    int status;
    pid_t w;
    do { w = waitpid(pid, &status, WNOHANG); } while(w < 0 && errno == EINTR);
    return w == pid || (w < 0 && errno == ECHILD);
}

void command_reap_sweep(void){
    pthread_mutex_lock(&g_reap_mu);
    for(int i = 0; i < COMMAND_REAP_MAX; i++)
        if(g_reap[i] > 0 && reap_once(g_reap[i])) g_reap[i] = 0;
    pthread_mutex_unlock(&g_reap_mu);
}

int command_reap_add(pid_t pid){
    int ok = 0;
    if(pid <= 0) return 0;
    pthread_mutex_lock(&g_reap_mu);
    for(int i = 0; i < COMMAND_REAP_MAX && !ok; i++)
        if(g_reap[i] <= 0){ g_reap[i] = pid; ok = 1; }
    pthread_mutex_unlock(&g_reap_mu);
    return ok;
}

int command_reap_free(void){
    int n = 0;
    command_reap_sweep();
    pthread_mutex_lock(&g_reap_mu);
    for(int i = 0; i < COMMAND_REAP_MAX; i++) if(g_reap[i] <= 0) n++;
    pthread_mutex_unlock(&g_reap_mu);
    return n;
}

int command_poll(pid_t pid, int *status){
    int st = 0;
    pid_t w;
    do { w = waitpid(pid, &st, WNOHANG); } while(w < 0 && errno == EINTR);
    if(w == pid){ if(status) *status = st; return 1; }
    if(w == 0) return 0;
    return -1;
}

void command_abort(pid_t pid){
    if(pid <= 0) return;
    kill(-pid, SIGKILL);
    kill(pid, SIGKILL);
    if(reap_once(pid)) return;
    long long deadline = now_ms() + COMMAND_REAP_WAIT_MS;
    for(;;){
        if(command_reap_add(pid)) return;
        if(now_ms() >= deadline) return;
        if(reap_once(pid)) return;
        usleep(10000);
    }
}

void command_run_kill(void){
    if(g_run_pgid > 0) kill(-(pid_t)g_run_pgid, SIGKILL);
    if(g_run_pid > 0) kill((pid_t)g_run_pid, SIGKILL);
}

int command_wait(char *const argv[], int timeout_ms){
    pid_t pid;
    if(command_spawn(&pid, argv) != 0) return -1;
    long long deadline = now_ms() + timeout_ms;
    for(;;){
        int status = 0;
        int r = command_poll(pid, &status);
        if(r == 1) return WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 0 : -1;
        if(r < 0) return -1;
        if(now_ms() >= deadline){ command_abort(pid); return -1; }
        usleep(10000);
    }
}

int command_run(char *const argv[], int timeout_ms){
    if(command_reap_free() < 1) return -1;
    sigset_t alrm, prev;
    sigemptyset(&alrm);
    sigaddset(&alrm, SIGALRM);
    sigprocmask(SIG_BLOCK, &alrm, &prev);
    pid_t pid;
    int rc = command_spawn(&pid, argv);
    if(rc){
        sigprocmask(SIG_SETMASK, &prev, NULL);
        fprintf(stderr, "command spawn failed: %s (%s)\n", argv[0], strerror(rc));
        return -1;
    }
    g_run_pid = pid;
    g_run_pgid = pid;
    sigprocmask(SIG_SETMASK, &prev, NULL);
    struct timespec t0;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    int result = -1;
    for(;;){
        int status = 0;
        sigprocmask(SIG_BLOCK, &alrm, NULL);
        pid_t w = waitpid(pid, &status, WNOHANG);
        if(w == pid){
            g_run_pid = 0;
            g_run_pgid = 0;
            sigprocmask(SIG_SETMASK, &prev, NULL);
            result = WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 0 : -1;
            break;
        }
        sigprocmask(SIG_SETMASK, &prev, NULL);
        if(w < 0 && errno != EINTR){ result = -1; break; }
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        long ms = (now.tv_sec - t0.tv_sec) * 1000 + (now.tv_nsec - t0.tv_nsec) / 1000000;
        if(ms >= timeout_ms){
            sigprocmask(SIG_BLOCK, &alrm, NULL);
            command_abort(pid);
            g_run_pid = 0;
            g_run_pgid = 0;
            sigprocmask(SIG_SETMASK, &prev, NULL);
            result = -1;
            break;
        }
        usleep(10000);
    }
    sigprocmask(SIG_BLOCK, &alrm, NULL);
    g_run_pid = 0;
    g_run_pgid = 0;
    sigprocmask(SIG_SETMASK, &prev, NULL);
    return result;
}

static void child_close(command_child_t *ch){
    if(ch->fd >= 0){ close(ch->fd); ch->fd = -1; }
}

static int child_start(command_child_t *ch, char *const argv[], char *out, size_t cap, int merge_err){
    int fds[2] = { -1, -1 };
    ch->pid = -1;
    ch->fd = -1;
    ch->done = 0;
    ch->status = -1;
    ch->out = out;
    ch->cap = out ? cap : 0;
    ch->len = 0;
    ch->truncated = 0;
    if(out && cap > 0){
        out[0] = 0;
        if(pipe2(fds, O_CLOEXEC) != 0) return -1;
        fcntl(fds[0], F_SETFL, fcntl(fds[0], F_GETFL) | O_NONBLOCK);
    }
    pid_t pid;
    int rc = spawn_at(&pid, argv, fds[1], merge_err ? fds[1] : -1, -1);
    if(fds[1] >= 0) close(fds[1]);
    if(rc){
        if(fds[0] >= 0) close(fds[0]);
        return rc;
    }
    ch->pid = pid;
    ch->fd = fds[0];
    return 0;
}

int command_child_start(command_child_t *ch, char *const argv[], char *out, size_t cap){
    return child_start(ch, argv, out, cap, 0);
}

static void child_truncate(command_child_t *ch){
    ch->truncated = 1;
    kill(-ch->pid, SIGKILL);
    kill(ch->pid, SIGKILL);
    child_close(ch);
}

static void child_drain(command_child_t *ch){
    if(ch->fd < 0 || !ch->out) return;
    for(;;){
        if(ch->len + 1 >= ch->cap){
            char extra;
            ssize_t x;
            do { x = read(ch->fd, &extra, 1); } while(x < 0 && errno == EINTR);
            if(x > 0) ch->truncated = 1;
            break;
        }
        ssize_t r = read(ch->fd, ch->out + ch->len, ch->cap - 1 - ch->len);
        if(r > 0){ ch->len += (size_t)r; continue; }
        if(r < 0 && errno == EINTR) continue;
        break;
    }
    if(ch->cap > 0) ch->out[ch->len] = 0;
    child_close(ch);
}

static void child_probe_extra(command_child_t *ch){
    char extra;
    ssize_t x;
    do { x = read(ch->fd, &extra, 1); } while(x < 0 && errno == EINTR);
    if(x > 0) child_truncate(ch);
    else if(x == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) child_close(ch);
}

static void child_read_ready(command_child_t *ch){
    if(ch->fd < 0 || !ch->out) return;
    if(ch->len + 1 >= ch->cap){ child_probe_extra(ch); return; }
    struct pollfd p = { ch->fd, POLLIN, 0 };
    if(poll(&p, 1, 0) <= 0) return;
    ssize_t r = read(ch->fd, ch->out + ch->len, ch->cap - 1 - ch->len);
    if(r > 0){
        ch->len += (size_t)r;
        ch->out[ch->len] = 0;
        if(ch->len + 1 >= ch->cap) child_probe_extra(ch);
        return;
    }
    if(r == 0) child_close(ch);
}

int command_child_poll(command_child_t *ch){
    if(!ch || ch->pid <= 0) return -1;
    if(ch->done) return 1;
    int status = 0;
    pid_t w;
    do { w = waitpid(ch->pid, &status, WNOHANG); } while(w < 0 && errno == EINTR);
    if(w == ch->pid){
        child_drain(ch);
        ch->status = status;
        ch->done = 1;
        return 1;
    }
    if(w == 0){
        child_read_ready(ch);
        return 0;
    }
    child_close(ch);
    ch->done = 1;
    return -1;
}

void command_child_abort(command_child_t *ch){
    if(!ch || ch->pid <= 0) return;
    if(!ch->done){
        command_abort(ch->pid);
        ch->done = 1;
        ch->status = -1;
    }
    child_close(ch);
}

int command_child_exit(const command_child_t *ch){
    if(!ch || !ch->done) return -1;
    return WIFEXITED(ch->status) ? WEXITSTATUS(ch->status) : -1;
}

size_t command_child_len(const command_child_t *ch){ return ch ? ch->len : 0; }
int command_child_truncated(const command_child_t *ch){ return ch ? ch->truncated : 0; }

static int child_wait(command_child_t *ch, int timeout_ms){
    long long deadline = timeout_ms > 0 ? now_ms() + timeout_ms : 0;
    for(;;){
        int r = command_child_poll(ch);
        if(r != 0) return r;
        if(deadline){
            long long left = deadline - now_ms();
            if(left <= 0){ command_child_abort(ch); return -1; }
            usleep(left < 10 ? (useconds_t)left * 1000 : 10000);
        } else usleep(2000);
    }
}

int command_capture(char *const argv[], char *out, size_t cap, size_t *len, int *truncated, int timeout_ms, int merge_err){
    command_child_t ch;
    if(len) *len = 0;
    if(truncated) *truncated = 0;
    if(child_start(&ch, argv, out, cap, merge_err) != 0) return -1;
    int r = child_wait(&ch, timeout_ms);
    if(len) *len = ch.len;
    if(truncated) *truncated = ch.truncated;
    return r > 0 ? command_child_exit(&ch) : -1;
}

int command_capture_shell(const char *cmd, char *out, size_t cap, size_t *len, int *truncated, int timeout_ms){
    char *argv[] = { "/bin/sh", "-c", (char *)cmd, NULL };
    return command_capture(argv, out, cap, len, truncated, timeout_ms, 0);
}
