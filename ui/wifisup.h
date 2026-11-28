/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#ifndef DISKOS_WIFISUP_H
#define DISKOS_WIFISUP_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

struct wifisup_proc { int pid; unsigned long long start; };

enum { WIFISUP_SCREEN_OTHER = 0, WIFISUP_SCREEN_WIFI, WIFISUP_SCREEN_WIFI_INFO };

enum {
    WIFISUP_LEASE_NONE,
    WIFISUP_LEASE_RELEASE,
    WIFISUP_LEASE_ACQUIRE,
    WIFISUP_LEASE_READY,
    WIFISUP_LEASE_FAILED,
};

struct wifisup_env {
    uint32_t (*now)(void);
    uint32_t (*inactive_time)(void);
    int (*screen_id)(void);
    int (*screen_is)(int kind);
    int (*backlight_on)(void);
    int (*conn_active)(void);
    int (*scan_active)(void);
    const char *(*current_ssid)(void);
    int (*cfg_get)(const char *key, int def);
    void (*cfg_set)(const char *key, int value);
    int (*saved_wifi)(int timeout_ms);
    int (*saved_radios)(int *wifi, int *bt, int timeout_ms);
    unsigned (*player_generation)(void);
    unsigned (*player_rx_frames)(void);
    void (*player_probe)(const char *frame);
    int (*bt_radio_on)(void);
    int (*radio_boot_arbitration)(void);
    int (*capture)(const char *cmd, char *out, size_t cap, int timeout_ms);
    int (*run)(const char *cmd);
    int (*radio_up)(int dhcp_absent);
    int (*radio_down)(void);
    int (*ipv4)(void);
    int (*signal)(pid_t pid, int sig);
    pid_t (*event_spawn)(const char *action_path);
    int (*event_poll)(pid_t pid);
    void (*event_abort)(pid_t pid);
    void (*toast)(const char *msg);
    void (*scan_fill)(void);
    void (*info_refresh)(void);
};

void wifisup_set_env(const struct wifisup_env *env);
void wifisup_reset(void);

void wifisup_init_intent(void);
void wifisup_supervise(void);
int  wifisup_connectivity(void);

void wifisup_radio_start(void);
void wifisup_radio_down(void);
int  wifisup_radio_on(void);
int  wifisup_wpa_ready(void);
int  wifisup_run(const char *cmd);
int  wifisup_sanitize_savenets(void);

void wifisup_retry_reset(void);
void wifisup_intent_bump(void);
void wifisup_step(void);
int  wifisup_net_id(void);

int  wifisup_lease_ready(const char *status);
int  wifisup_lease_phase(void);
int  wifisup_ssid_decode(const char *in, int inlen, char *out, int cap);
void wifisup_event(const char *line);

#endif
