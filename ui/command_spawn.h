/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef COMMAND_SPAWN_H
#define COMMAND_SPAWN_H
#include <stddef.h>
#include <sys/types.h>

typedef struct {
    pid_t pid;
    int fd;
    int done;
    int status;
    char *out;
    size_t cap;
    size_t len;
    int truncated;
} command_child_t;

int command_spawn(pid_t *pid, char *const argv[]);
int command_spawn_io(pid_t *pid, char *const argv[], int out_fd, int pass_fd);
int command_spawn_lifetime(pid_t *pid, char *const argv[]);
int command_wait(char *const argv[], int timeout_ms);
int command_run(char *const argv[], int timeout_ms);
int command_capture(char *const argv[], char *out, size_t cap, size_t *len, int *truncated, int timeout_ms, int merge_err);
int command_capture_shell(const char *cmd, char *out, size_t cap, size_t *len, int *truncated, int timeout_ms);

int command_poll(pid_t pid, int *status);
void command_abort(pid_t pid);
void command_run_kill(void);

int command_child_start(command_child_t *ch, char *const argv[], char *out, size_t cap);
int command_child_poll(command_child_t *ch);
void command_child_abort(command_child_t *ch);
int command_child_exit(const command_child_t *ch);
size_t command_child_len(const command_child_t *ch);
int command_child_truncated(const command_child_t *ch);

void command_reap_sweep(void);
int command_reap_free(void);
int command_reap_add(pid_t pid);
#endif
