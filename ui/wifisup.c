/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#include "wifisup.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef WIFISUP_PROC_ROOT
#define WIFISUP_PROC_ROOT "/proc"
#endif
#ifndef WIFISUP_RFKILL_ROOT
#define WIFISUP_RFKILL_ROOT "/sys/class/rfkill"
#endif
#ifndef WIFISUP_TMP_DIR
#define WIFISUP_TMP_DIR "/tmp"
#endif

#define WIFISUP_WCLI "/usr/sbin/wpa_cli -i wlan0 "
#define WIFISUP_CFG_PDBG "pdbg"

#define RECO_SETTLE_MS 9000
#define RECO_GIVEUP_MS 30000
#define RECO_WINDOW_MS 30000
#define RECO_PROBE_MS  1000

#define LEASE_FAIL_MIN_MS 1000
#define LEASE_FAIL_MAX_MS 30000
#define LEASE_EVENT_MIN_MS 1000
#define LEASE_EVENT_STABLE_MS 5000

static struct wifisup_env env;

struct wifi_proc { int pid; unsigned long long start; };
struct wifi_obs { struct wifi_proc wpa, dhcp; int id, ip, idle, sockets, allowed; char ssid[64]; };
static struct {
    struct wifi_obs net; unsigned epoch, intent, player; uint32_t since;
    int phase, seen_empty, release_evidence, released, resume;
} g_lease;
static char g_lease_dir[256];
static long g_lease_offset;
static pid_t g_lease_helper;
static uint32_t g_lease_check, g_lease_retry_ms = 100;
static uint32_t g_lease_fail_ms = LEASE_FAIL_MIN_MS;
static uint32_t g_lease_event_ms = LEASE_EVENT_MIN_MS, g_lease_event_due, g_lease_event_at;
static int g_lease_settled;

static int      g_reco_hold;
static unsigned g_reco_gen = 0xFFFFFFFFu;
static unsigned g_reco_rx0, g_reco_epoch0;
static uint32_t g_reco_armed_at, g_reco_first_rx_at, g_reco_probe_at, g_reco_eval_at;
static int      g_reco_seen_rx;

static uint32_t g_wifi_last_start;
static int      g_sanitize_pending = 1;
static unsigned g_intent_epoch;

static uint32_t g_sup_lease_check;
static uint32_t g_sup_last_check;
static int      g_sup_first = 1;
static unsigned g_step_intent, g_step_player;
static int      g_step_want_prev = -1, g_step_lit_prev, g_step_screen_prev = -1;
static uint32_t g_step_input_prev;

static uint32_t tick(void){ return env.now ? env.now() : 0; }
static int cfg_get(const char *key, int def){ return env.cfg_get ? env.cfg_get(key, def) : def; }
static void cfg_set(const char *key, int value){ if(env.cfg_set) env.cfg_set(key, value); }
static unsigned player_generation(void){ return env.player_generation ? env.player_generation() : 0; }
static int radio_boot_arbitration(void){ return env.radio_boot_arbitration ? env.radio_boot_arbitration() : 0; }
static int bt_radio_on(void){ return env.bt_radio_on ? env.bt_radio_on() : 0; }
static int ui_screen_id(void){ return env.screen_id ? env.screen_id() : 0; }
static int ui_screen_is(int kind){ return env.screen_is ? env.screen_is(kind) : 0; }
static int ui_backlight_on(void){ return env.backlight_on ? env.backlight_on() : 0; }
static int ui_conn_active(void){ return env.conn_active ? env.conn_active() : 0; }
static int ui_scan_active(void){ return env.scan_active ? env.scan_active() : 0; }
static const char *ui_ssid(void){ return env.current_ssid ? env.current_ssid() : ""; }
static int capture(const char *cmd, char *out, size_t cap, int timeout_ms){
    if(out && cap) out[0] = 0;
    return env.capture ? env.capture(cmd, out, cap, timeout_ms) : 0;
}
static int shell_run(const char *cmd){ return env.run ? env.run(cmd) : -1; }

void wifisup_set_env(const struct wifisup_env *e){
    if(e) env = *e;
    else memset(&env, 0, sizeof env);
}

void wifisup_reset(void){
    memset(&g_lease, 0, sizeof g_lease);
    g_lease_dir[0] = 0; g_lease_offset = 0; g_lease_helper = 0;
    g_lease_check = 0; g_lease_retry_ms = 100; g_lease_settled = 0;
    g_lease_fail_ms = LEASE_FAIL_MIN_MS;
    g_lease_event_ms = LEASE_EVENT_MIN_MS; g_lease_event_due = 0;
    g_lease_event_at = 0;
    g_reco_hold = 0; g_reco_gen = 0xFFFFFFFFu;
    g_reco_rx0 = g_reco_epoch0 = 0;
    g_reco_armed_at = g_reco_first_rx_at = g_reco_probe_at = g_reco_eval_at = 0;
    g_reco_seen_rx = 0;
    g_wifi_last_start = 0; g_sanitize_pending = 1; g_intent_epoch = 0;
    g_sup_lease_check = 0; g_sup_last_check = 0; g_sup_first = 1;
    g_step_intent = g_step_player = 0;
    g_step_want_prev = -1; g_step_lit_prev = 0; g_step_screen_prev = -1;
    g_step_input_prev = 0;
}

static int wifi_ssid_hex(char c){
    if(c >= '0' && c <= '9') return c - '0';
    if(c >= 'a' && c <= 'f') return c - 'a' + 10;
    if(c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

int wifisup_ssid_decode(const char *in, int inlen, char *out, int cap){
    int o = 0;
    for(int i=0;i<inlen;i++){
        unsigned char c = (unsigned char)in[i], v = c;
        if(c == '\\'){
            if(++i >= inlen) return -1;
            char e = in[i];
            if(e == '\\' || e == '"') v = (unsigned char)e;
            else if(e == 'x'){
                int h = 0;
                for(int k=1;k<=2;k++){
                    if(i + k >= inlen) return -1;
                    int dv = wifi_ssid_hex(in[i+k]);
                    if(dv < 0) return -1;
                    h = h * 16 + dv;
                }
                v = (unsigned char)h; i += 2;
            }
            else if(e == 'n') v = '\n';
            else if(e == 'r') v = '\r';
            else if(e == 't') v = '\t';
            else if(e == 'e') v = 27;
            else return -1;
        }
        if(v < 0x20 || v == 0x7f) return -1;
        if(o >= 32 || o >= cap - 1) return -1;
        out[o++] = (char)v;
    }
    out[o] = 0;
    return o;
}

int wifisup_run(const char *cmd){ return shell_run(cmd); }

void wifisup_init_intent(void){
    if(cfg_get("wifi_on", -1) >= 0) return;
    if(!env.saved_wifi) return;
    int on = env.saved_wifi(1000);
    if(on >= 0) cfg_set("wifi_on", on);
}

static int wifi_reco_decide(int db_wifi, int db_bt, int eff_wifi, int eff_bt, int want_wifi, int user_changed){
    return db_wifi == 0 && db_bt == 1 && eff_wifi == 0 && eff_bt == 1 && want_wifi == 1 && !user_changed;
}

static int read_saved_radios(int *wifi, int *bt){
    if(!env.saved_radios) return 0;
    return env.saved_radios(wifi, bt, RECO_PROBE_MS);
}

static int wifi_rfkill_blocked(void){
    for(int i = 0; i < 12; i++){
        char p[320]; snprintf(p, sizeof p, "%s/rfkill%d/type", WIFISUP_RFKILL_ROOT, i);
        FILE *f = fopen(p, "r"); if(!f) continue;
        char t[16] = {0}; char *r = fgets(t, sizeof t, f); fclose(f);
        if(!r || strncmp(t, "wlan", 4) != 0) continue;
        snprintf(p, sizeof p, "%s/rfkill%d/soft", WIFISUP_RFKILL_ROOT, i);
        f = fopen(p, "r"); if(!f) return -1;
        int soft = -1; if(fscanf(f, "%d", &soft) != 1) soft = -1; fclose(f);
        snprintf(p, sizeof p, "%s/rfkill%d/hard", WIFISUP_RFKILL_ROOT, i);
        f = fopen(p, "r"); if(!f) return -1;
        int hard = -1; if(fscanf(f, "%d", &hard) != 1) hard = -1; fclose(f);
        return soft == 1 || hard == 1 ? 1 : (soft == 0 && hard == 0 ? 0 : -1);
    }
    return -1;
}

static int wifi_effective(void){
    char buf[64] = {0};
    int rc = capture("pidof wpa_supplicant 2>/dev/null; echo done", buf, sizeof buf, RECO_PROBE_MS);
    if(rc <= 0 || !strstr(buf, "done")) return -1;
    int daemon = (buf[0] >= '0' && buf[0] <= '9');
    int blocked = wifi_rfkill_blocked();
    if(daemon || blocked == 0) return 1;
    return blocked == 1 ? 0 : -1;
}

static void wifi_reconcile_poll(void){
    if(!radio_boot_arbitration()){ g_reco_hold = 0; return; }
    unsigned gen = player_generation(), rx = env.player_rx_frames ? env.player_rx_frames() : 0;
    uint32_t now = tick();
    int first_generation = 0;
    if(gen != g_reco_gen){
        first_generation = (g_reco_gen == 0xFFFFFFFFu);
        g_reco_gen = gen; g_reco_hold = 1; g_reco_rx0 = rx; g_reco_epoch0 = g_intent_epoch;
        g_reco_armed_at = now; g_reco_seen_rx = 0; g_reco_probe_at = now - 1000; g_reco_eval_at = now - RECO_PROBE_MS;
    }
    if(!g_reco_hold) return;
    if(g_intent_epoch != g_reco_epoch0){ g_reco_hold = 0; return; }
    if(cfg_get("wifi_on", 1) == 0){ g_reco_hold = 0; return; }
    if(first_generation){
        int dbw, dbb;
        if(read_saved_radios(&dbw, &dbb) && dbb == 0){
            g_reco_hold = 0;
            fprintf(stderr, "radio reconcile (gen %u): saved Bluetooth off, released boot hold\n", gen);
            return;
        }
    }
    if(!g_reco_seen_rx){
        if(rx == g_reco_rx0){
            if(now - g_reco_armed_at >= RECO_GIVEUP_MS){ g_reco_hold = 0; return; }
            if(now - g_reco_probe_at >= 1000){ g_reco_probe_at = now; if(env.player_probe) env.player_probe("02020008"); }
            return;
        }
        g_reco_seen_rx = 1; g_reco_first_rx_at = now;
    }
    if(now - g_reco_first_rx_at < RECO_SETTLE_MS) return;
    if(now - g_reco_eval_at < 1000) return;
    g_reco_eval_at = now;
    int dbw = -1, dbb = -1;
    if(!read_saved_radios(&dbw, &dbb)) dbw = dbb = -1;
    int effw = wifi_effective(), effb = bt_radio_on();
    if(tick() - g_reco_first_rx_at >= RECO_WINDOW_MS){ g_reco_hold = 0; return; }
    if(g_intent_epoch != g_reco_epoch0){ g_reco_hold = 0; return; }
    if(!cfg_get(WIFISUP_CFG_PDBG, 0) && wifi_reco_decide(dbw, dbb, effw, effb, cfg_get("wifi_on", 1), 0)){
        cfg_set("wifi_on", 0);
        if(env.toast) env.toast("Wi-Fi off: Bluetooth was on");
        fprintf(stderr, "radio reconcile (gen %u): accepted stock's Bluetooth-priority boot, wifi_on=0\n", gen);
        g_reco_hold = 0;
        return;
    }
    if(now - g_reco_first_rx_at >= RECO_WINDOW_MS) g_reco_hold = 0;
}

static int wifi_proc_stat(int pid, struct wifi_proc *p, int *parent){
    char path[320], buf[1024]; snprintf(path, sizeof path, "%s/%d/stat", WIFISUP_PROC_ROOT, pid);
    FILE *f = fopen(path, "r"); if(!f) return 0;
    char *r = fgets(buf, sizeof buf, f); fclose(f);
    char *q = r ? strrchr(buf, ')') : NULL; if(!q || q[1] != ' ') return 0;
    char *save, *t = strtok_r(q + 2, " ", &save); unsigned long long start = 0;
    for(int field = 3; t && field <= 22; field++, t = strtok_r(NULL, " ", &save)){
        if(field == 4) *parent = atoi(t);
        if(field == 22) start = strtoull(t, NULL, 10);
    }
    p->pid = pid; p->start = start; return start != 0;
}

static int wifi_proc_match(int pid, const char *name){
    char path[320], buf[2048]; snprintf(path, sizeof path, "%s/%d/cmdline", WIFISUP_PROC_ROOT, pid);
    FILE *f = fopen(path, "r"); if(!f) return errno == ENOENT ? 0 : -1;
    size_t n = fread(buf, 1, sizeof buf - 1, f); int err = ferror(f); fclose(f); buf[n] = 0;
    if(err || n == sizeof buf - 1) return -1;
    if(!n) return 0;
    const char *first = strrchr(buf, '/'); first = first ? first + 1 : buf;
    int app = 0, iface = 0;
    for(size_t i = 0; i < n; ){
        const char *arg = buf + i, *base = strrchr(arg, '/'); base = base ? base + 1 : arg;
        if((i == 0 || (i == strlen(buf) + 1 && !strcmp(first, "busybox"))) && !strcmp(base, name)) app = 1;
        if(!strcmp(arg, "-iwlan0")) iface = 1;
        if(!strcmp(arg, "-i") && i + strlen(arg) + 1 < n && !strcmp(arg + strlen(arg) + 1, "wlan0")) iface = 1;
        i += strlen(arg) + 1;
    }
    return app && iface;
}

static int wifi_proc_find(const char *name, struct wifi_proc *p){
    DIR *d = opendir(WIFISUP_PROC_ROOT); if(!d) return 0;
    struct dirent *e; int count = 0, parent; struct wifi_proc found = {0};
    while((e = readdir(d))){
        int pid = atoi(e->d_name); if(pid <= 0) continue;
        int match = wifi_proc_match(pid, name);
        if(match < 0){ count += 2; continue; }
        if(!match) continue;
        count++;
        if(wifi_proc_stat(pid, &found, &parent)) *p = found; else count += 2;
    }
    closedir(d); if(count != 1) memset(p, 0, sizeof *p); return count == 1;
}

static int wifi_dhcp_absent(void){
    DIR *d = opendir(WIFISUP_PROC_ROOT); if(!d) return -1;
    struct dirent *e; int absent = 1;
    while((e = readdir(d))){
        int pid = atoi(e->d_name); if(pid <= 0) continue;
        int match = wifi_proc_match(pid, "udhcpc");
        if(match < 0) absent = -1;
        else if(match){ absent = 0; break; }
    }
    closedir(d); return absent;
}

static int wifi_proc_eq(struct wifi_proc a, struct wifi_proc b){ return a.pid && a.pid == b.pid && a.start == b.start; }

static int wifi_dhcp_idle(struct wifi_proc p, int *sockets){
    char path[320], link[128]; int idle = 1; *sockets = 0;
    DIR *d = opendir(WIFISUP_PROC_ROOT); if(!d) return 0;
    struct dirent *e; struct wifi_proc child; int parent;
    while((e = readdir(d))){
        int pid = atoi(e->d_name);
        if(pid > 0 && (!wifi_proc_stat(pid, &child, &parent) || parent == p.pid)) idle = 0;
    }
    closedir(d); snprintf(path, sizeof path, "%s/%d/fd", WIFISUP_PROC_ROOT, p.pid);
    d = opendir(path); if(!d) return 0;
    while((e = readdir(d))){
        if(e->d_name[0] == '.') continue;
        char fd[512]; snprintf(fd, sizeof fd, "%s/%.32s", path, e->d_name);
        ssize_t n = readlink(fd, link, sizeof link - 1); if(n < 0){ idle = 0; continue; }
        link[n] = 0; if(!strncmp(link, "socket:[", 8)) (*sockets)++;
    }
    closedir(d); return idle;
}

static int wifi_ipv4(void){ return env.ipv4 ? env.ipv4() : -1; }

static void wifi_lease_observe(struct wifi_obs *o, const char *status){
    memset(o, 0, sizeof *o); o->id = -1; o->ip = wifi_ipv4();
    wifi_proc_find("wpa_supplicant", &o->wpa); wifi_proc_find("udhcpc", &o->dhcp);
    for(const char *l = status; l && *l; ){
        if(!strncmp(l, "id=", 3)) o->id = atoi(l + 3);
        if(!strncmp(l, "ssid=", 5)){
            const char *end = strchr(l + 5, '\n');
            int len = end ? (int)(end - l - 5) : (int)strlen(l + 5);
            if(wifisup_ssid_decode(l + 5, len, o->ssid, sizeof o->ssid) < 0) o->ssid[0] = 0;
        }
        l = strchr(l, '\n'); if(l) l++;
    }
    o->allowed = !g_reco_hold && cfg_get("wifi_on", 1) && wifi_rfkill_blocked() == 0 &&
        o->wpa.pid && o->dhcp.pid && o->ip >= 0 && o->id >= 0 && o->ssid[0] &&
        (strstr(status, "\nwpa_state=COMPLETED\n") || !strncmp(status, "wpa_state=COMPLETED\n", 20));
    if(o->dhcp.pid) o->idle = wifi_dhcp_idle(o->dhcp, &o->sockets);
}

static int wifi_lease_matches(const struct wifi_obs *o){
    return wifi_proc_eq(o->wpa, g_lease.net.wpa) && wifi_proc_eq(o->dhcp, g_lease.net.dhcp) &&
        o->id == g_lease.net.id && !strcmp(o->ssid, g_lease.net.ssid) &&
        g_lease.intent == g_intent_epoch && g_lease.player == player_generation();
}

static int wifi_lease_signal_context(int sig){
    char status[2048]; capture(WIFISUP_WCLI "status 2>/dev/null", status, sizeof status, 1000);
    struct wifi_obs o; wifi_lease_observe(&o, status);
    if(!o.allowed || !wifi_lease_matches(&o)) return 0;
    if(sig == SIGUSR2) g_lease.release_evidence |= o.ip == 1 || o.sockets || !o.idle;
    return sig != SIGUSR1 || (o.ip == 0 && o.idle && !o.sockets);
}

static int wifi_dhcp_signal(struct wifi_proc expected, int sig){
    struct wifi_proc current = {0};
    return wifi_lease_signal_context(sig) && wifi_proc_find("udhcpc", &current) &&
        wifi_proc_eq(expected, current) && env.signal && env.signal(current.pid, sig) == 0;
}

static void wifi_lease_advance(const struct wifi_obs *o, uint32_t now){
    int same_owner = wifi_proc_eq(o->dhcp, g_lease.net.dhcp);
    if(o->dhcp.pid && !same_owner) g_lease.released = g_lease.release_evidence = 0;
    if(same_owner && g_lease.release_evidence &&
       (g_lease.phase == WIFISUP_LEASE_RELEASE || g_lease.phase == WIFISUP_LEASE_FAILED) &&
       now != g_lease.since && o->ip == 0 && o->idle && !o->sockets)
        g_lease.released = 1;
    if(o->ip != 0 || !o->idle || o->sockets) g_lease.released = 0;
    if(!o->allowed){
        if(o->ip == 0 && !g_lease.epoch) g_lease.seen_empty = 1;
        if(g_lease.phase == WIFISUP_LEASE_RELEASE || g_lease.phase == WIFISUP_LEASE_ACQUIRE){
            g_lease.resume = g_lease.phase; g_lease.phase = WIFISUP_LEASE_FAILED;
        }
        if(g_lease.epoch && o->dhcp.pid && !same_owner) g_lease.phase = WIFISUP_LEASE_NONE;
        return;
    }
    if(g_lease.phase == WIFISUP_LEASE_FAILED && g_lease.resume == WIFISUP_LEASE_ACQUIRE &&
       wifi_lease_matches(o) && now - g_lease.since <= 30000){
        g_lease.phase = WIFISUP_LEASE_ACQUIRE; g_lease.resume = WIFISUP_LEASE_NONE;
    }
    if(!wifi_lease_matches(o) || g_lease.phase == WIFISUP_LEASE_NONE ||
       (g_lease.phase == WIFISUP_LEASE_FAILED && now - g_lease.since >= 1000)){
        int first = !g_lease.epoch && g_lease.seen_empty && o->ip == 0;
        int boot_ready = !g_lease.epoch && o->ip == 1 && o->idle;
        g_lease.net = *o; g_lease.intent = g_intent_epoch; g_lease.player = player_generation();
        g_lease.epoch++; g_lease.since = now; g_lease.seen_empty = first || boot_ready; g_lease.resume = WIFISUP_LEASE_NONE;
        if(boot_ready) g_lease.phase = WIFISUP_LEASE_READY;
        else if(first){
            if(o->idle && !o->sockets) (void)wifi_dhcp_signal(o->dhcp, SIGUSR1);
            g_lease.phase = WIFISUP_LEASE_ACQUIRE;
        } else if(g_lease.released){
            g_lease.seen_empty = 1;
            g_lease.phase = wifi_dhcp_signal(o->dhcp, SIGUSR1) ? WIFISUP_LEASE_ACQUIRE : WIFISUP_LEASE_FAILED;
            if(g_lease.phase == WIFISUP_LEASE_ACQUIRE) g_lease.released = g_lease.release_evidence = 0;
        } else {
            g_lease.release_evidence |= o->ip == 1 || o->sockets || !o->idle;
            g_lease.phase = wifi_dhcp_signal(o->dhcp, SIGUSR2) ? WIFISUP_LEASE_RELEASE : WIFISUP_LEASE_FAILED;
        }
        return;
    }
    if(g_lease.phase == WIFISUP_LEASE_READY){ if(!o->ip) g_lease.phase = WIFISUP_LEASE_FAILED; return; }
    if(now - g_lease.since > 30000){ g_lease.phase = WIFISUP_LEASE_FAILED; return; }
    if(g_lease.phase == WIFISUP_LEASE_RELEASE){
        if(o->ip == 1 || o->sockets || !o->idle) g_lease.release_evidence = 1;
        if(g_lease.released){
            g_lease.seen_empty = 1; g_lease.since = now;
            g_lease.phase = wifi_dhcp_signal(o->dhcp, SIGUSR1) ? WIFISUP_LEASE_ACQUIRE : WIFISUP_LEASE_FAILED;
            if(g_lease.phase == WIFISUP_LEASE_ACQUIRE) g_lease.released = g_lease.release_evidence = 0;
        }
    } else if(g_lease.phase == WIFISUP_LEASE_ACQUIRE && g_lease.seen_empty && o->ip == 1 && o->idle)
        g_lease.phase = WIFISUP_LEASE_READY;
}

int wifisup_lease_ready(const char *status){
    if(g_lease.phase != WIFISUP_LEASE_READY) return 0;
    struct wifi_obs o; wifi_lease_observe(&o, status);
    return o.allowed && o.ip == 1 && o.idle && wifi_lease_matches(&o);
}

int wifisup_lease_phase(void){ return g_lease.phase; }

int wifisup_net_id(void){ return g_lease.net.id; }

static void wifi_lease_events(void){
    if(g_lease_helper > 0){
        if(env.event_poll && env.event_poll(g_lease_helper) == 0){
            if(tick() - g_lease_event_at >= LEASE_EVENT_STABLE_MS) g_lease_event_ms = LEASE_EVENT_MIN_MS;
            return;
        }
        g_lease_helper = 0;
    }
    if((int32_t)(tick() - g_lease_event_due) < 0) return;
    if(!g_lease_dir[0]){
        snprintf(g_lease_dir, sizeof g_lease_dir, "%s/diskos-wifi-XXXXXX", WIFISUP_TMP_DIR);
        if(!mkdtemp(g_lease_dir)){ g_lease_dir[0] = 0; return; }
        char path[320]; snprintf(path, sizeof path, "%s/action", g_lease_dir);
        FILE *f = fopen(path, "w"); if(!f) return;
        fprintf(f, "#!/bin/sh\nprintf '%%s %%s\\n' \"$$\" \"$2\" >> %s/event\n", g_lease_dir);
        fclose(f); if(chmod(path, 0700)) return;
    }
    if(!env.event_spawn) return;
    char path[320]; snprintf(path, sizeof path, "%s/action", g_lease_dir);
    pid_t pid = env.event_spawn(path);
    g_lease_helper = pid > 0 ? pid : 0;
    g_lease_event_at = tick();
    g_lease_event_due = tick() + g_lease_event_ms;
    g_lease_event_ms *= 2;
    if(g_lease_event_ms > LEASE_FAIL_MAX_MS) g_lease_event_ms = LEASE_FAIL_MAX_MS;
}

static int wifi_lease_slow(void){
    return (g_lease.phase == WIFISUP_LEASE_FAILED || g_lease.phase == WIFISUP_LEASE_NONE) && !ui_conn_active() && !ui_scan_active() &&
        !(g_lease.resume == WIFISUP_LEASE_ACQUIRE && tick() - g_lease.since <= 30000);
}

static void wifi_lease_retry_reset(void){
    g_lease_retry_ms = 100; g_lease_check = tick() - 100;
}

static void wifi_lease_backoff_reset(void){
    g_lease_fail_ms = LEASE_FAIL_MIN_MS;
    g_lease_event_ms = LEASE_EVENT_MIN_MS;
    g_lease_event_due = tick();
}

void wifisup_retry_reset(void){
    wifi_lease_retry_reset();
    wifi_lease_backoff_reset();
    g_lease_check = tick() - LEASE_FAIL_MIN_MS;
}

void wifisup_intent_bump(void){ g_intent_epoch++; wifi_lease_backoff_reset(); }

static uint32_t wifi_lease_interval(void){
    uint32_t ms = wifi_lease_slow() ? g_lease_retry_ms : 100;
    if(g_lease.phase == WIFISUP_LEASE_FAILED && g_lease_fail_ms > ms) ms = g_lease_fail_ms;
    return ms;
}

static void wifi_lease_step(void){
    int want_now = cfg_get("wifi_on", 1), lit = ui_backlight_on(), screen = ui_screen_id();
    unsigned gen = player_generation();
    uint32_t t, idle;
    do { t = tick(); idle = env.inactive_time ? env.inactive_time() : 0; } while(tick() != t);
    uint32_t input = t - idle;
    int intent_changed = g_step_intent != g_intent_epoch;
    if(intent_changed || g_step_player != gen || g_step_want_prev != want_now ||
       (lit && !g_step_lit_prev) || g_step_screen_prev != screen || input != g_step_input_prev){
        if(g_lease.phase != WIFISUP_LEASE_FAILED) wifi_lease_retry_reset();
    }
    if(intent_changed){
        wifi_lease_retry_reset();
        wifi_lease_backoff_reset();
        g_lease_check = tick() - LEASE_FAIL_MIN_MS;
    }
    g_step_intent = g_intent_epoch; g_step_player = gen; g_step_want_prev = want_now;
    g_step_lit_prev = lit; g_step_screen_prev = screen; g_step_input_prev = input;
    if(!wifi_lease_slow()) g_lease_retry_ms = 100;
    int gated = wifi_lease_slow() || g_lease.phase == WIFISUP_LEASE_FAILED;
    if(gated && tick() - g_lease_check < wifi_lease_interval()) return;
    g_lease_check = tick();
    if(g_lease.phase == WIFISUP_LEASE_FAILED){
        g_lease_fail_ms *= 2;
        if(g_lease_fail_ms > LEASE_FAIL_MAX_MS) g_lease_fail_ms = LEASE_FAIL_MAX_MS;
    }
    if(!cfg_get("wifi_on", 1)) {
        g_lease.phase = WIFISUP_LEASE_FAILED; g_lease.resume = WIFISUP_LEASE_NONE;
        if(g_lease_helper > 0){
            if(env.event_poll && env.event_poll(g_lease_helper) == 0){
                if(env.event_abort) env.event_abort(g_lease_helper);
            } else g_lease_helper = 0;
        }
        if(ui_screen_is(WIFISUP_SCREEN_WIFI_INFO) && env.info_refresh) env.info_refresh();
        g_lease_settled = 1;
        return;
    }
    wifi_lease_events();
    char status[2048];
    capture(WIFISUP_WCLI "status 2>/dev/null", status, sizeof status, 1000);
    struct wifi_obs o; wifi_lease_observe(&o, status); wifi_lease_advance(&o, tick());
    g_lease.net.allowed = o.allowed && o.ip == 1 && o.idle;
    if(!o.allowed || g_lease.phase == WIFISUP_LEASE_READY || g_lease.phase == WIFISUP_LEASE_FAILED) g_lease_settled = 1;
    if(g_lease.phase == WIFISUP_LEASE_READY) g_lease_fail_ms = LEASE_FAIL_MIN_MS;
    if(wifi_lease_slow()){
        g_lease_retry_ms *= 2;
        if(g_lease_retry_ms > 4000) g_lease_retry_ms = 4000;
    } else g_lease_retry_ms = 100;
    if(ui_backlight_on()){
        const char *cur = o.allowed && g_lease.phase == WIFISUP_LEASE_READY ? o.ssid : "";
        if(ui_screen_is(WIFISUP_SCREEN_WIFI) && !ui_scan_active() && strcmp(cur, ui_ssid()) && env.scan_fill) env.scan_fill();
        if(ui_screen_is(WIFISUP_SCREEN_WIFI_INFO) && env.info_refresh) env.info_refresh();
    }
}

void wifisup_step(void){ wifi_lease_step(); }

static int lease_event_line(const char *event){
    if(strstr(event, "DISCONNECTED")){
        g_lease.net.allowed = 0;
        if(g_lease.phase == WIFISUP_LEASE_RELEASE || g_lease.phase == WIFISUP_LEASE_ACQUIRE){
            g_lease.resume = g_lease.phase; g_lease.phase = WIFISUP_LEASE_FAILED;
        }
    } else if(!strstr(event, "CONNECTED")) return 0;
    wifisup_retry_reset();
    wifi_lease_step();
    return 1;
}

void wifisup_event(const char *line){ (void)lease_event_line(line); }

static int wifi_lease_consume(void){
    if(!g_lease_dir[0]) return 0;
    char path[320], event[128]; snprintf(path, sizeof path, "%s/event", g_lease_dir);
    FILE *f = fopen(path, "r"); if(!f) return 0;
    if(fseek(f, g_lease_offset, SEEK_SET)){ fclose(f); return 0; }
    int consumed = 0;
    while(fgets(event, sizeof event, f)){
        if(!strchr(event, '\n')) break;
        g_lease_offset = ftell(f);
        consumed += lease_event_line(event);
    }
    fclose(f); return consumed;
}

static int wifi_radio_on_at(void){
    char buf[256];
    capture("pidof wpa_supplicant 2>/dev/null", buf, sizeof buf, 1000);
    return buf[0] ? 1 : 0;
}

int wifisup_radio_on(void){ return wifi_radio_on_at(); }

int wifisup_wpa_ready(void){
    char buf[64];
    capture(WIFISUP_WCLI "ping 2>/dev/null", buf, sizeof buf, 1000);
    return strstr(buf, "PONG") != NULL;
}

int wifisup_sanitize_savenets(void){
    if(!wifisup_wpa_ready()) return 0;
    shell_run(WIFISUP_WCLI "set update_config 1 >/dev/null 2>&1");
    shell_run(WIFISUP_WCLI "enable_network all >/dev/null 2>&1");
    char buf[4096];
    capture(WIFISUP_WCLI "list_networks 2>/dev/null", buf, sizeof buf, 1000);
    char *l = strchr(buf, '\n'); if(l) l++;
    while(l && *l){
        int nid;
        if(sscanf(l, "%d", &nid) == 1){
            char c[160];
            snprintf(c, sizeof c, WIFISUP_WCLI "set_network %d frequency 0 >/dev/null 2>&1", nid);
            shell_run(c);
        }
        l = strchr(l, '\n'); if(l) l++;
    }
    shell_run(WIFISUP_WCLI "save_config >/dev/null 2>&1");
    g_sanitize_pending = 0;
    return 1;
}

static int wifi_up(void){
    int absent = wifi_dhcp_absent();
    if(absent < 0) return -1;
    return env.radio_up ? env.radio_up(absent) : -1;
}

void wifisup_radio_start(void){
    (void)wifi_up();
    g_wifi_last_start = tick();
    g_sanitize_pending = 1;
}

void wifisup_radio_down(void){ if(env.radio_down) (void)env.radio_down(); }

void wifisup_supervise(void){
    wifi_reconcile_poll();
    if(g_reco_hold) return;
    int event = wifi_lease_consume();
    if(!event && tick() - g_sup_lease_check >= 100 &&
       (g_lease.phase == WIFISUP_LEASE_NONE || g_lease.phase == WIFISUP_LEASE_RELEASE ||
        g_lease.phase == WIFISUP_LEASE_ACQUIRE || g_lease.phase == WIFISUP_LEASE_FAILED)){
        g_sup_lease_check = tick(); wifi_lease_step();
    }
    if(!g_sup_first && tick() - g_sup_last_check < 5000) return;
    g_sup_first = 0; g_sup_last_check = tick();

    wifi_lease_step();
    int up   = wifi_radio_on_at();
    int want = cfg_get("wifi_on", 1);

    if(up && g_sanitize_pending && !ui_conn_active() && wifisup_sanitize_savenets()) g_sanitize_pending = 0;

    if(!up && want){
        if(!g_wifi_last_start || tick() - g_wifi_last_start > 30000){
            g_wifi_last_start = tick();
            g_sanitize_pending = 1;
            (void)wifi_up();
        }
    } else if(up && !want){
        wifisup_radio_down();
    }
}

int wifisup_connectivity(void){
    if(!cfg_get("wifi_on", 1)) return 0;
    if(g_reco_hold || !g_lease_settled) return -1;
    return g_lease.net.allowed && g_lease.phase == WIFISUP_LEASE_READY &&
           g_lease.intent == g_intent_epoch && g_lease.player == player_generation();
}
