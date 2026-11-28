/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#include "wifisup.h"
#include <assert.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef WIFISUP_PROC_ROOT
#error "the Makefile points WIFISUP_PROC_ROOT at a temp dir"
#endif
#ifndef WIFISUP_RFKILL_ROOT
#error "the Makefile points WIFISUP_RFKILL_ROOT at a temp dir"
#endif
#ifndef WIFISUP_TMP_DIR
#error "the Makefile points WIFISUP_TMP_DIR at a temp dir"
#endif

static uint32_t g_now;
static uint32_t g_input_at = 1000;
static int g_screen_id = 11;
static int g_screen_kind = WIFISUP_SCREEN_OTHER;
static int g_lit = 1;
static int g_conn_active, g_scan_active;
static char g_ui_ssid[64] = "";
static int g_wifi_on = 1, g_pdbg;
static int g_db_wifi = 1, g_db_bt = 1, g_many_ok = 1;
static unsigned g_gen = 1, g_rx;
static int g_probe_calls, g_bt_on = 1, g_arb;
static char g_status[512];
static char g_list[512];
static char g_ping[32];
static char g_effective[64];
static int g_radio_on;
static char g_run[16][96];
static int g_run_n;
static int g_radio_up_calls, g_radio_up_absent = -2, g_radio_down_calls;
static int g_ip;
static int g_sig_pid[16], g_sig_num[16];
static int g_sig_n;
static int g_scan_fill_calls, g_info_refresh_calls;
static char g_toast[96];
static int g_status_calls;
static uint32_t g_status_at[256];
static int g_event_spawn_calls;

static uint32_t f_now(void){ return g_now; }
static uint32_t f_inactive(void){ return g_now - g_input_at; }
static int f_screen_id(void){ return g_screen_id; }
static int f_screen_is(int kind){ return kind == g_screen_kind; }
static int f_backlight_on(void){ return g_lit; }
static int f_conn_active(void){ return g_conn_active; }
static int f_scan_active(void){ return g_scan_active; }
static const char *f_current_ssid(void){ return g_ui_ssid; }
static int f_cfg_get(const char *key, int def){
    if(!strcmp(key, "wifi_on")) return g_wifi_on;
    if(!strcmp(key, "pdbg")) return g_pdbg;
    return def;
}
static void f_cfg_set(const char *key, int value){
    if(!strcmp(key, "wifi_on")) g_wifi_on = value;
}
static int f_saved_wifi(int timeout_ms){ (void)timeout_ms; return g_db_wifi; }
static int f_saved_radios(int *wifi, int *bt, int timeout_ms){
    (void)timeout_ms;
    if(!g_many_ok) return 0;
    *wifi = g_db_wifi; *bt = g_db_bt;
    return 1;
}
static unsigned f_player_generation(void){ return g_gen; }
static unsigned f_player_rx(void){ return g_rx; }
static void f_player_probe(const char *frame){ (void)frame; g_probe_calls++; }
static int f_bt_radio_on(void){ return g_bt_on; }
static int f_radio_boot_arbitration(void){ return g_arb; }
static int f_capture(const char *cmd, char *out, size_t cap, int timeout_ms){
    (void)timeout_ms;
    const char *v = "";
    if(strstr(cmd, "status")){ v = g_status; g_status_at[g_status_calls < 256 ? g_status_calls : 255] = g_now; g_status_calls++; }
    else if(strstr(cmd, "list_networks")) v = g_list;
    else if(strstr(cmd, "ping")) v = g_ping;
    else if(strstr(cmd, "signal_poll")) v = "";
    else if(strstr(cmd, "scan_results")) v = "";
    else if(strstr(cmd, "; echo done")) v = g_effective;
    else if(strstr(cmd, "pidof wpa_supplicant")) v = g_radio_on ? "123\n" : "";
    snprintf(out, cap, "%s", v);
    return (int)strlen(out);
}
static int f_run(const char *cmd){
    assert(g_run_n < 16);
    snprintf(g_run[g_run_n++], sizeof g_run[0], "%s", cmd);
    return 0;
}
static int f_radio_up(int absent){ g_radio_up_calls++; g_radio_up_absent = absent; return 0; }
static int f_radio_down(void){ g_radio_down_calls++; return 0; }
static int f_ipv4(void){ return g_ip; }
static int f_signal(pid_t pid, int sig){
    assert(g_sig_n < 16);
    g_sig_pid[g_sig_n] = (int)pid; g_sig_num[g_sig_n] = sig; g_sig_n++;
    return 0;
}
static pid_t f_event_spawn(const char *path){ (void)path; g_event_spawn_calls++; return 0; }
static int f_event_poll(pid_t pid){ (void)pid; return 1; }
static void f_event_abort(pid_t pid){ (void)pid; }
static void f_toast(const char *msg){ snprintf(g_toast, sizeof g_toast, "%s", msg); }
static void f_scan_fill(void){ g_scan_fill_calls++; }
static void f_info_refresh(void){ g_info_refresh_calls++; }

static const struct wifisup_env env = {
    .now = f_now, .inactive_time = f_inactive,
    .screen_id = f_screen_id, .screen_is = f_screen_is, .backlight_on = f_backlight_on,
    .conn_active = f_conn_active, .scan_active = f_scan_active, .current_ssid = f_current_ssid,
    .cfg_get = f_cfg_get, .cfg_set = f_cfg_set,
    .saved_wifi = f_saved_wifi, .saved_radios = f_saved_radios,
    .player_generation = f_player_generation, .player_rx_frames = f_player_rx,
    .player_probe = f_player_probe,
    .bt_radio_on = f_bt_radio_on, .radio_boot_arbitration = f_radio_boot_arbitration,
    .capture = f_capture, .run = f_run,
    .radio_up = f_radio_up, .radio_down = f_radio_down,
    .ipv4 = f_ipv4, .signal = f_signal,
    .event_spawn = f_event_spawn, .event_poll = f_event_poll, .event_abort = f_event_abort,
    .toast = f_toast, .scan_fill = f_scan_fill, .info_refresh = f_info_refresh,
};

static void sh(const char *fmt, ...){
    char cmd[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(cmd, sizeof cmd, fmt, ap);
    va_end(ap);
    assert(system(cmd) == 0);
}
static void mkdir_p(const char *path){ sh("mkdir -p '%s'", path); }
static void write_text(const char *path, const char *text){
    FILE *f = fopen(path, "wb"); assert(f);
    assert(fwrite(text, 1, strlen(text), f) == strlen(text));
    assert(fclose(f) == 0);
}
static void write_stat(int pid, const char *comm, int ppid, unsigned long long start){
    char p[512], b[512];
    snprintf(p, sizeof p, "%s/%d/stat", WIFISUP_PROC_ROOT, pid);
    int n = snprintf(b, sizeof b, "%d (%s) S %d", pid, comm, ppid);
    for(int field = 5; field <= 21; field++) n += snprintf(b + n, sizeof b - (size_t)n, " 0");
    snprintf(b + n, sizeof b - (size_t)n, " %llu\n", start);
    write_text(p, b);
}
static void write_cmdline(int pid, const char *a0, const char *a1, const char *a2){
    char p[512];
    snprintf(p, sizeof p, "%s/%d/cmdline", WIFISUP_PROC_ROOT, pid);
    FILE *f = fopen(p, "wb"); assert(f);
    assert(fwrite(a0, 1, strlen(a0) + 1, f) == strlen(a0) + 1);
    assert(fwrite(a1, 1, strlen(a1) + 1, f) == strlen(a1) + 1);
    assert(fwrite(a2, 1, strlen(a2) + 1, f) == strlen(a2) + 1);
    assert(fclose(f) == 0);
}
static void set_rfkill(int blocked){
    char p[512];
    snprintf(p, sizeof p, "%s/rfkill0", WIFISUP_RFKILL_ROOT); mkdir_p(p);
    snprintf(p, sizeof p, "%s/rfkill0/type", WIFISUP_RFKILL_ROOT); write_text(p, "wlan\n");
    snprintf(p, sizeof p, "%s/rfkill0/soft", WIFISUP_RFKILL_ROOT); write_text(p, blocked ? "1\n" : "0\n");
    snprintf(p, sizeof p, "%s/rfkill0/hard", WIFISUP_RFKILL_ROOT); write_text(p, "0\n");
}
static void make_lease_procs(void){
    char p[512];
    snprintf(p, sizeof p, "%s/%d", WIFISUP_PROC_ROOT, 10); mkdir_p(p);
    snprintf(p, sizeof p, "%s/%d", WIFISUP_PROC_ROOT, 20); mkdir_p(p);
    snprintf(p, sizeof p, "%s/%d/fd", WIFISUP_PROC_ROOT, 20); mkdir_p(p);
    write_stat(10, "wpa_supplicant", 1, 1000);
    write_cmdline(10, "wpa_supplicant", "-iwlan0", "-c");
    write_stat(20, "udhcpc", 1, 2000);
    write_cmdline(20, "udhcpc", "-i", "wlan0");
}
static void set_status_ready(int id, const char *ssid){
    snprintf(g_status, sizeof g_status, "wpa_state=COMPLETED\nid=%d\nssid=%s\nip_address=10.0.0.2\n", id, ssid);
}
static void setup(void){
    sh("rm -rf '%s' '%s' '%s'", WIFISUP_PROC_ROOT, WIFISUP_RFKILL_ROOT, WIFISUP_TMP_DIR);
    mkdir_p(WIFISUP_PROC_ROOT);
    mkdir_p(WIFISUP_RFKILL_ROOT);
    mkdir_p(WIFISUP_TMP_DIR);
    set_rfkill(0);
    make_lease_procs();
    g_status[0] = 0; g_list[0] = 0; g_ping[0] = 0;
    snprintf(g_effective, sizeof g_effective, "done\n");
    g_now = 1000; g_input_at = 1000;
    g_screen_id = 11; g_screen_kind = WIFISUP_SCREEN_OTHER; g_lit = 1;
    g_conn_active = g_scan_active = 0;
    g_ui_ssid[0] = 0;
    g_wifi_on = 1; g_pdbg = 0; g_db_wifi = 1; g_db_bt = 1; g_many_ok = 1;
    g_gen = 1; g_rx = 0; g_probe_calls = 0; g_bt_on = 1; g_arb = 0;
    g_radio_on = 0; g_run_n = 0; g_radio_up_calls = 0; g_radio_up_absent = -2;
    g_radio_down_calls = 0; g_ip = 0; g_sig_n = 0;
    g_scan_fill_calls = g_info_refresh_calls = 0; g_toast[0] = 0; g_status_calls = 0;
    g_event_spawn_calls = 0;
    wifisup_reset();
    wifisup_set_env(&env);
}
static void settle_boot_ready(void){
    g_ip = 1; g_radio_on = 1; g_screen_id = 16; g_screen_kind = WIFISUP_SCREEN_WIFI;
    set_status_ready(0, "Home");
    wifisup_step();
}
static int count_sig(int sig){
    int n = 0;
    for(int i = 0; i < g_sig_n; i++) if(g_sig_num[i] == sig) n++;
    return n;
}

static void boot_lease_is_ready_without_release(void){
    setup();
    settle_boot_ready();
    assert(wifisup_lease_phase() == WIFISUP_LEASE_READY);
    assert(wifisup_connectivity() == 1);
    assert(g_sig_n == 0);
    assert(g_radio_up_calls == 0 && g_run_n == 0);
}

static void network_switch_releases_and_reacquires(void){
    setup();
    settle_boot_ready();
    set_status_ready(1, "Other");
    g_now += 10;
    wifisup_step();
    assert(wifisup_lease_phase() == WIFISUP_LEASE_RELEASE);
    assert(count_sig(SIGUSR2) == 1);
    g_ip = 0;
    g_now += 10;
    wifisup_step();
    assert(wifisup_lease_phase() == WIFISUP_LEASE_ACQUIRE);
    assert(count_sig(SIGUSR1) == 1);
    g_ip = 1;
    g_now += 10;
    wifisup_step();
    assert(wifisup_lease_phase() == WIFISUP_LEASE_READY);
    assert(wifisup_connectivity() == 1);
}

static void first_association_wakes_idle_udhcpc_once(void){
    setup();
    g_ip = 0; g_radio_on = 1; g_screen_id = 16; g_screen_kind = WIFISUP_SCREEN_WIFI;
    snprintf(g_status, sizeof g_status, "wpa_state=SCANNING\n");
    wifisup_step();
    assert(wifisup_lease_phase() == WIFISUP_LEASE_NONE);
    set_status_ready(0, "Home");
    g_now += 200;
    wifisup_step();
    assert(wifisup_lease_phase() == WIFISUP_LEASE_ACQUIRE);
    assert(count_sig(SIGUSR1) == 1);
    g_now += 300;
    wifisup_step();
    assert(count_sig(SIGUSR1) == 1);
}

static void none_fast_polls_and_backs_off_to_four_seconds(void){
    setup();
    g_radio_on = 1; g_screen_id = 16; g_screen_kind = WIFISUP_SCREEN_WIFI;
    snprintf(g_status, sizeof g_status, "wpa_state=SCANNING\n");
    g_ip = 0;
    for(int i = 0; i < 210; i++){
        g_now = 1000 + (uint32_t)i * 100;
        wifisup_supervise();
    }
    assert(g_status_calls >= 6);
    assert(g_status_at[0] == 1000);
    uint32_t prev = g_status_at[0];
    uint32_t first_delta = g_status_at[1] - prev;
    assert(first_delta == 200);
    prev = g_status_at[1];
    uint32_t max_delta = 0;
    for(int i = 2; i < g_status_calls && i < 8; i++){
        uint32_t d = g_status_at[i] - prev;
        if(d > max_delta) max_delta = d;
        prev = g_status_at[i];
    }
    assert(max_delta == 4000);
}

static void disconnected_fails_and_connected_retries(void){
    setup();
    g_ip = 0; g_radio_on = 1; g_screen_id = 16; g_screen_kind = WIFISUP_SCREEN_WIFI;
    snprintf(g_status, sizeof g_status, "wpa_state=SCANNING\n");
    wifisup_step();
    set_status_ready(0, "Home");
    g_now += 200;
    wifisup_step();
    assert(wifisup_lease_phase() == WIFISUP_LEASE_ACQUIRE);

    snprintf(g_status, sizeof g_status, "wpa_state=DISCONNECTED\n");
    g_now += 10;
    wifisup_event("wlan0: CTRL-EVENT-DISCONNECTED bssid=00:11 reason=3\n");
    assert(wifisup_lease_phase() == WIFISUP_LEASE_FAILED);

    set_status_ready(0, "Home");
    g_now += 10;
    int calls = g_status_calls;
    wifisup_event("wlan0: CTRL-EVENT-CONNECTED bssid=00:11\n");
    assert(wifisup_lease_phase() == WIFISUP_LEASE_ACQUIRE);
    assert(g_status_calls > calls);
}

static void disconnected_during_release_fails(void){
    setup();
    settle_boot_ready();
    set_status_ready(1, "Other");
    g_now += 10;
    wifisup_step();
    assert(wifisup_lease_phase() == WIFISUP_LEASE_RELEASE);
    snprintf(g_status, sizeof g_status, "wpa_state=DISCONNECTED\n");
    g_now += 10;
    wifisup_event("wlan0: CTRL-EVENT-DISCONNECTED bssid=00:11 reason=3\n");
    assert(wifisup_lease_phase() == WIFISUP_LEASE_FAILED);
}

static void enter_release_failure(void){
    settle_boot_ready();
    set_status_ready(1, "Other");
    g_now += 10;
    wifisup_step();
    assert(wifisup_lease_phase() == WIFISUP_LEASE_RELEASE);
    snprintf(g_status, sizeof g_status, "wpa_state=DISCONNECTED\n");
    g_now += 10;
    wifisup_event("wlan0: CTRL-EVENT-DISCONNECTED bssid=00:11 reason=3\n");
    assert(wifisup_lease_phase() == WIFISUP_LEASE_FAILED);
}

static int status_calls_since(int base){ return g_status_calls - base; }

static void failed_state_backs_off_status_captures(void){
    setup();
    enter_release_failure();
    int base = g_status_calls;
    uint32_t start = g_now;
    for(int i = 1; i <= 300; i++){ g_now = start + (uint32_t)i * 100; wifisup_supervise(); }
    int calls = status_calls_since(base);
    assert(calls >= 3 && calls <= 6);
}

static void ui_input_during_failed_does_not_starve_retry(void){
    setup();
    enter_release_failure();
    int base = g_status_calls;
    uint32_t start = g_now;
    for(int i = 1; i <= 150; i++){
        g_now = start + (uint32_t)i * 200;
        g_input_at = g_now;
        wifisup_step();
    }
    int calls = status_calls_since(base);
    assert(calls >= 3 && calls <= 6);
}

static void intent_bump_restores_failed_retry(void){
    setup();
    enter_release_failure();
    uint32_t start = g_now;
    for(int i = 1; i <= 400; i++){ g_now = start + (uint32_t)i * 100; wifisup_step(); }
    int base = g_status_calls;
    g_now += 100;
    wifisup_intent_bump();
    g_now += 100;
    wifisup_step();
    assert(status_calls_since(base) == 1);
}

static void ready_transition_resets_failed_backoff(void){
    setup();
    settle_boot_ready();
    set_status_ready(1, "Other");
    g_now += 10;
    wifisup_step();
    assert(wifisup_lease_phase() == WIFISUP_LEASE_RELEASE);
    g_ip = 0;
    g_now += 10;
    wifisup_step();
    assert(wifisup_lease_phase() == WIFISUP_LEASE_ACQUIRE);
    snprintf(g_status, sizeof g_status, "wpa_state=DISCONNECTED\n");
    g_now += 10;
    wifisup_event("wlan0: CTRL-EVENT-DISCONNECTED bssid=00:11 reason=3\n");
    assert(wifisup_lease_phase() == WIFISUP_LEASE_FAILED);
    uint32_t start = g_now;
    for(int i = 1; i <= 200; i++){ g_now = start + (uint32_t)i * 100; wifisup_step(); }
    set_status_ready(1, "Other");
    g_ip = 1;
    g_now += 100;
    wifisup_event("wlan0: CTRL-EVENT-CONNECTED bssid=00:11\n");
    assert(wifisup_lease_phase() == WIFISUP_LEASE_READY);
    g_ip = 0;
    g_now += 100;
    wifisup_step();
    assert(wifisup_lease_phase() == WIFISUP_LEASE_FAILED);
    int base = g_status_calls;
    uint32_t failed_at = g_now;
    for(int i = 1; i <= 20 && g_status_calls == base; i++){
        g_now = failed_at + (uint32_t)i * 100;
        wifisup_step();
    }
    assert(g_status_calls > base);
    assert(g_now - failed_at <= 1500);
}

static void event_listener_respawn_backs_off(void){
    setup();
    g_ip = 0; g_radio_on = 1; g_screen_id = 16; g_screen_kind = WIFISUP_SCREEN_WIFI;
    snprintf(g_status, sizeof g_status, "wpa_state=SCANNING\n");
    wifisup_step();
    set_status_ready(0, "Home");
    g_now += 200;
    wifisup_step();
    assert(wifisup_lease_phase() == WIFISUP_LEASE_ACQUIRE);
    int base = g_event_spawn_calls;
    uint32_t start = g_now;
    for(int i = 1; i <= 120; i++){ g_now = start + (uint32_t)i * 100; wifisup_step(); }
    int spawns = g_event_spawn_calls - base;
    assert(spawns >= 2 && spawns <= 6);
}

static void bluetooth_priority_keeps_radio_down(void){
    setup();
    g_arb = 1; g_gen = 1; g_rx = 0;
    g_db_wifi = 0; g_db_bt = 1;
    g_ip = 0; g_radio_on = 0; g_bt_on = 1;
    snprintf(g_effective, sizeof g_effective, "done\n");
    set_rfkill(1);
    g_now = 1000; wifisup_supervise();
    g_rx = 1; g_now = 2000; wifisup_supervise();
    g_now = 11000; wifisup_supervise();
    assert(g_wifi_on == 0);
    assert(!strcmp(g_toast, "Wi-Fi off: Bluetooth was on"));
    assert(g_radio_up_calls == 0);
}

static void bluetooth_off_lets_radio_come_up(void){
    setup();
    g_arb = 1; g_gen = 1; g_rx = 0;
    g_db_wifi = 0; g_db_bt = 0;
    g_ip = 0; g_radio_on = 0;
    g_now = 1000;
    wifisup_supervise();
    assert(g_radio_up_calls == 1);
    assert(g_radio_up_absent == 0);
}

static void connectivity_needs_ready_and_matching_identity(void){
    setup();
    assert(wifisup_connectivity() == -1);
    setup(); g_wifi_on = 0;
    assert(wifisup_connectivity() == 0);
    setup(); settle_boot_ready();
    assert(wifisup_connectivity() == 1);
    wifisup_intent_bump();
    assert(wifisup_connectivity() == 0);
    setup(); settle_boot_ready();
    g_gen = 2;
    assert(wifisup_connectivity() == 0);
}

int main(void){
    boot_lease_is_ready_without_release();
    network_switch_releases_and_reacquires();
    first_association_wakes_idle_udhcpc_once();
    none_fast_polls_and_backs_off_to_four_seconds();
    disconnected_fails_and_connected_retries();
    disconnected_during_release_fails();
    failed_state_backs_off_status_captures();
    ui_input_during_failed_does_not_starve_retry();
    intent_bump_restores_failed_retry();
    ready_transition_resets_failed_backoff();
    event_listener_respawn_backs_off();
    bluetooth_priority_keeps_radio_down();
    bluetooth_off_lets_radio_come_up();
    connectivity_needs_ready_and_matching_identity();
    puts("wifisup_test: ok");
    return 0;
}
