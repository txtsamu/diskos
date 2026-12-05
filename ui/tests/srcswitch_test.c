/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#include "srcswitch.h"
#include "sdio.h"
#include "session.h"
#include "outseq.h"
#include "outroute.h"
#include "admit.h"
#include "usbdbg.h"
#include "ipc.h"
#include "config.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <fcntl.h>

#if !defined(OUT_USB_CARD) || !defined(SD_EXPORT_MARKER) || !defined(OUT_USB_ANY_CARD)
#error "the Makefile points OUT_USB_CARD, OUT_USB_ANY_CARD and SD_EXPORT_MARKER at a temp dir"
#endif

#define MAXF 64
static char g_log[MAXF][16];
static int g_n, g_fail_from = -1;
static int g_fail_at = -1;
static int g_playing;
static int g_detected = -1;
static int g_reapplied;
static unsigned g_gen = 1;
#define PAUSE "0201000C0000"
int ipc_send_cmd(const char *frame){
    assert(g_n < MAXF);
    snprintf(g_log[g_n], sizeof g_log[0], "%s", frame);
    int idx = g_n++;
    if((g_fail_from >= 0 && idx >= g_fail_from) || idx == g_fail_at) return -1;
    if(!strcmp(frame, PAUSE)) g_playing = !g_playing;
    return 0;
}
unsigned ipc_generation(void){ return g_gen; }
int ipc_is_ready(void){ return 1; }
void ipc_get_view(player_view_t *out){
    memset(out, 0, sizeof *out);
    out->have_track = 1; snprintf(out->path, sizeof out->path, "/music/a.flac");
    out->position_ms = 0; out->volume = 40;
}
static struct { char key[24]; int v; } g_cfg[8]; static int g_ncfg;
int cfg_get_int(const char *key, int def){ for(int i = 0; i < g_ncfg; i++) if(!strcmp(g_cfg[i].key, key)) return g_cfg[i].v; return def; }
int cfg_set_int(const char *key, int v){
    for(int i = 0; i < g_ncfg; i++) if(!strcmp(g_cfg[i].key, key)){ g_cfg[i].v = v; return 0; }
    assert(g_ncfg < 8); snprintf(g_cfg[g_ncfg].key, sizeof g_cfg[0].key, "%s", key); g_cfg[g_ncfg++].v = v; return 0;
}

static uint32_t g_now;
static int g_mounted = 1, g_exported, g_attached, g_gadget, g_scan, g_power, g_host_confirmed, g_restarts;
static int g_dac_info_resets;
static const char *g_admit;
static const char *g_blocked;
static char g_toast[64][96]; static int g_ntoast;
static srcswitch_event_t g_ev[32]; static int g_nev;
static uint32_t env_now(void){ return g_now; }
static int env_mounted(void){ return g_mounted; }
static int env_exported(void){ return g_exported; }
static int env_host_confirmed(void){ return g_host_confirmed; }
static int env_attached(void){ return g_attached; }
static int env_gadget(void){ return g_gadget; }
static int env_guarded(void){ return 1; }
static int env_playing(void){ return g_playing; }
static int env_scan_active(void){ return g_scan; }
static void env_nothing(void){}
static void env_restart(void){ g_restarts++; }
static void env_toast(const char *s){ assert(g_ntoast < 64); snprintf(g_toast[g_ntoast++], sizeof g_toast[0], "%s", s); }
static void env_volume(int v){ (void)v; }
const char *admit_check(admit_what_t what){ (void)what; return g_admit; }
static int env_seek(long ms){ (void)ms; return 0; }
static int env_power(void){ return g_power; }
static int env_detected(void){ return g_detected >= 0 ? g_detected : session_source_mode(); }
static void env_reapply(void){ g_reapplied++; }
static void env_dac_info_reset(void){ g_dac_info_resets++; }
static const struct srcswitch_env env = {
    .now = env_now, .host_attached = env_attached, .dac_gadget_present = env_gadget,
    .playing = env_playing, .toast = env_toast, .set_volume = env_volume,
    .seek_to = env_seek, .external_power = env_power, .detected_mode = env_detected, .reapply_audio = env_reapply,
    .dac_info_reset = env_dac_info_reset,
};
static const struct sd_env sd_env = {
    .now = env_now, .media_mounted = env_mounted, .exported_to_host = env_exported, .host_confirmed = env_host_confirmed,
    .player_guarded = env_guarded, .playing = env_playing, .scan_active = env_scan_active, .scan_if_library_empty = env_nothing,
    .art_cancel = env_nothing, .card_returned = env_nothing, .restart = env_restart, .toast = env_toast,
    .send_source = srcswitch_send_source,
};
static const char *env_switch_blocked(void){ return g_blocked; }
static int env_dbg_active(void){ return usbdbg_active(); }
static const struct outroute_env renv = { .now = env_now, .playing = env_playing, .switch_blocked = env_switch_blocked, .toast = env_toast, .seek_to = env_seek, .usb_debug_active = env_dbg_active };

static int g_dbg_bound, g_dbg_present, g_dbg_stock, g_dbg_host, g_dbg_pid, g_dbg_aborts, g_job_never, g_job_ms = 2000;
static int g_on_rc, g_on_leaves, g_off_rc;
static char g_spawned[8][12]; static int g_nspawn;
static struct { int pid, verb_on; uint32_t t0; } g_job;
static int dbg_spawn(const char *verb){
    assert(g_nspawn < 8);
    snprintf(g_spawned[g_nspawn++], sizeof g_spawned[0], "%s", verb);
    g_job.pid = ++g_dbg_pid; g_job.t0 = g_now; g_job.verb_on = !strcmp(verb, "usb-on");
    return g_job.pid;
}
static int dbg_reap(int pid){
    assert(pid == g_job.pid);
    if(g_job_never || g_now - g_job.t0 < (uint32_t)g_job_ms) return USBDBG_RUNNING;
    if(g_job.verb_on){
        if(g_on_rc == 0) g_dbg_bound = g_dbg_present = 1;
        else if(g_on_leaves) g_dbg_present = 1;
        return g_on_rc;
    }
    if(g_off_rc == 0) g_dbg_bound = g_dbg_present = 0;
    return g_off_rc;
}
static void dbg_abort(int pid){ assert(pid == g_job.pid); g_dbg_aborts++; }
static int dbg_bound(void){ return g_dbg_bound; }
static int dbg_present(void){ return g_dbg_present; }
static int dbg_stock(void){ return g_dbg_stock; }
static int dbg_host(void){ return g_dbg_host; }
static const struct usbdbg_env uenv = {
    .now = env_now, .spawn = dbg_spawn, .reap = dbg_reap, .abort = dbg_abort, .bound = dbg_bound,
    .present = dbg_present, .stock_gadget = dbg_stock, .host_connected = dbg_host, .toast = env_toast,
};
static void on_event(srcswitch_event_t ev){ assert(g_nev < 32); g_ev[g_nev++] = ev; }

#define R6 "0666000C0006"
#define R3 "0666000C0003"
#define G0 "0642000C0000"
#define G1 "0642000C0001"
#define G2 "0642000C0002"
#define G5 "0642000C0005"
#define W8 "0657000C0008"
#define W1 "0657000C0001"
#define W6 "0657000C0006"
#define B0 "0818000C0000"
#define SRC_PENDING "src_pending"

static void usb_card(int present){
    char p[160]; snprintf(p, sizeof p, "%s/usbid", OUT_USB_CARD);
    if(present){ int fd = open(p, O_WRONLY | O_CREAT, 0600); assert(fd >= 0); close(fd); } else unlink(p);
}
static void setup(void){
    char d[160]; snprintf(d, sizeof d, "%s", OUT_USB_CARD);
    char *slash = strrchr(d, '/'); if(slash){ *slash = 0; mkdir(d, 0700); *slash = '/'; }
    mkdir(d, 0700); usb_card(0); unlink(SD_EXPORT_MARKER);
    g_now = 1000; g_detected = -1; g_reapplied = 0; g_dac_info_resets = 0;
    outroute_init(&renv); srcswitch_set_env(&env); sd_set_env(&sd_env); srcswitch_set_listener(on_event); usbdbg_set_env(&uenv);
    assert(sd_gate_poll(1) == SD_GATE_OPENED);
    srcswitch_init();
    assert(sd_local_playback_allowed());
}
static void run(int ms){ for(int t = 0; t < ms; t += 100){ g_now += 100; srcswitch_tick(); } }
static int idx(const char *frame, int from){ for(int i = from; i < g_n; i++) if(!strcmp(g_log[i], frame)) return i; return -1; }
static int count(const char *frame){ int c = 0; for(int i = 0; i < g_n; i++) if(!strcmp(g_log[i], frame)) c++; return c; }
static int toasted(const char *s){ for(int i = 0; i < g_ntoast; i++) if(!strcmp(g_toast[i], s)) return 1; return 0; }
static int evented(srcswitch_event_t e){ for(int i = 0; i < g_nev; i++) if(g_ev[i] == e) return 1; return 0; }
static void expect_frames(const char *what, const char *const *want, int n){
    if(g_n != n){ fprintf(stderr, "%s: %d frames sent, want %d:", what, g_n, n); for(int i = 0; i < g_n; i++) fprintf(stderr, " %s", g_log[i]); fprintf(stderr, "\n"); assert(0); }
    for(int i = 0; i < n; i++)
        if(strcmp(g_log[i], want[i])){ fprintf(stderr, "%s: frame %d is %s, want %s\n", what, i, g_log[i], want[i]); assert(0); }
}

static int spawned(const char *verb, int from){ for(int i = from; i < g_nspawn; i++) if(!strcmp(g_spawned[i], verb)) return i; return -1; }
static void usb_debug_on(void){
    setup();
    assert(ui_set_source_mode(SRCSWITCH_MODE_USB_DEBUG) == 0);
    run(2200);
    assert(usbdbg_state() == USBDBG_ON && !modes_source_switch_busy());
    g_n = 0; g_ntoast = 0; g_nev = 0; g_nspawn = 0;
}
static void usb_audio_to_usb_dac_via_local(void){
    setup(); usb_card(1);
    outroute_set(OUT_USB);
    assert(ui_set_source_mode(1) == 0);
    assert(g_n == 0 && outroute_busy() && modes_source_switch_busy() && srcswitch_via_local_pending());
    assert(toasted("Leaving USB Audio..."));
    assert(ui_set_source_mode(2) < 0);
    run(200);
    const char *internal[] = { R6, G0, W8 };
    expect_frames("route to internal", internal, 3);
    assert(outroute_route() == OUT_INTERNAL && !outroute_busy());
    assert(modes_source_switch_busy() && session_source_mode() == 0);
    run(2700); assert(g_n == 3 && session_source_mode() == 0);
    run(500);
    const char *all[] = { R6, G0, W8, R6, G2, W1 };
    expect_frames("then USB DAC", all, 6);
    assert(session_source_mode() == 1 && !srcswitch_via_local_pending() && !modes_source_switch_busy());
    assert(evented(SRCSWITCH_EV_SETTLE_RESTART) && evented(SRCSWITCH_EV_CHANGED) && !evented(SRCSWITCH_EV_ABANDONED));
    assert(toasted("Switching to USB DAC") && cfg_get_int("src_mode", -1) == 1 && cfg_get_int("usb_audio_on", -1) == 0);
}
static void usb_dac_ordered_exit(void){
    setup(); session_set_source_mode(1); g_attached = 1; g_gadget = 1;
    assert(ui_set_source_mode(0) == 0);
    const char *g0[] = { G0 };
    expect_frames("exit starts with 0642 0", g0, 1);
    assert(toasted("Leaving USB DAC... (up to 20 s)") && modes_source_switch_busy() && !outroute_busy());
    assert(ui_set_source_mode(2) < 0 && g_n == 1);
    run(5000); assert(g_n == 1 && session_source_mode() == 1);
    g_gadget = 0; run(100);
    run(1300); assert(g_n == 1 && modes_source_switch_busy());
    assert(!evented(SRCSWITCH_EV_SETTLE_RESTART));
    run(200);
    const char *all[] = { G0, R6, G0, W8 };
    expect_frames("then Local", all, 4);
    assert(session_source_mode() == 0 && !modes_source_switch_busy());
    assert(evented(SRCSWITCH_EV_SETTLE_RESTART) && !evented(SRCSWITCH_EV_ABANDONED));
}
static void usb_dac_exit_times_out(void){
    setup(); session_set_source_mode(1); g_attached = 1; g_gadget = 1;
    assert(ui_set_source_mode(0) == 0);
    run(30000); assert(modes_source_switch_busy());
    run(200);
    assert(!modes_source_switch_busy() && session_source_mode() == 1 && g_n == 1);
    assert(toasted("Couldn't leave USB DAC - unplug the cable first") && evented(SRCSWITCH_EV_ABANDONED));
}
static void usb_dac_to_storage_exit_then_local_then_export(void){
    setup(); session_set_source_mode(1); g_attached = 1; g_gadget = 1;
    assert(ui_set_source_mode(3) == 0);
    g_gadget = 0; run(2000);
    const char *s1[] = { G0, R6, G0, W8 };
    expect_frames("exit + Local", s1, 4);
    assert(session_source_mode() == 0 && srcswitch_via_local_pending() && evented(SRCSWITCH_EV_SETTLE_RESTART));
    run(2400); assert(g_n == 4);
    run(300);
    assert(session_source_mode() == 3 && sd_switch_pending() && !srcswitch_via_local_pending());
    run(200);
    const char *s2[] = { G0, R6, G0, W8, R6, G1, W8 };
    expect_frames("then the export", s2, 7);
    assert(count(G0) == 2 && toasted("Switching to USB storage"));
}
static void host_role_never_goes_straight_to_storage(void){
    setup(); usb_card(1);
    g_playing = 1; outroute_set(OUT_USB);
    assert(ui_set_source_mode(3) == 0);
    assert(g_n == 1 && !strcmp(g_log[0], PAUSE) && !g_playing);
    run(5000);
    assert(sd_switch_pending());
    run(300);
    const char *want[] = { PAUSE, R6, G0, W8, R6, G1, W8 };
    expect_frames("storage from USB Audio", want, 7);
    assert(idx(G1, 0) > idx(G0, 0) && count(PAUSE) == 1);
    assert(outroute_route() == OUT_INTERNAL);
}
static void local_to_storage_is_direct(void){
    setup();
    assert(ui_set_source_mode(3) == 0 && g_n == 0 && session_source_mode() == 3);
    run(200);
    const char *want[] = { R6, G1, W8 };
    expect_frames("direct storage", want, 3);
}
static void failed_leave_abandons_and_recovers(void){
    setup(); usb_card(1);
    outroute_set(OUT_USB);
    g_fail_from = 1;
    assert(ui_set_source_mode(1) == 0);
    run(1000);
    assert(toasted("Output state uncertain - recovering") && outroute_busy() && outroute_route() == OUT_INTERNAL);
    run(9500);
    assert(evented(SRCSWITCH_EV_ABANDONED) && toasted("Couldn't return to Local - mode not changed"));
    assert(!srcswitch_via_local_pending() && session_source_mode() == 0);
    assert(idx(G2, 0) < 0 && idx(W1, 0) < 0 && outroute_busy());
    g_fail_from = -1; run(600);
    assert(!outroute_busy() && toasted("Internal DAC restored"));
    assert(outroute_route() == OUT_INTERNAL);
}
static void failed_step_then_retry_lands(void){
    setup(); usb_card(1);
    outroute_set(OUT_USB);
    g_fail_at = 1;
    assert(ui_set_source_mode(2) == 0);
    run(700);
    const char *retried[] = { R6, G0, R6, G0, W8 };
    expect_frames("internal sequence retried in full", retried, 5);
    assert(toasted("Output switch failed - internal DAC restored") && !outroute_busy() && outroute_route() == OUT_INTERNAL);
    run(3000);
    assert(session_source_mode() == 2 && idx("0657000C0006", 0) > 0 && toasted("Switching to Bluetooth receiving"));
}
static void deferred_pick_refused_is_abandoned(void){
    setup(); session_set_source_mode(1);
    assert(ui_set_source_mode(3) == 0 && session_source_mode() == 0 && srcswitch_via_local_pending());
    const char *l[] = { R6, G0, W8 };
    expect_frames("to Local", l, 3);
    g_scan = 1; run(3300);
    assert(evented(SRCSWITCH_EV_ABANDONED) && toasted("Let the library scan finish first"));
    assert(!srcswitch_via_local_pending() && !modes_source_switch_busy() && session_source_mode() == 0 && g_n == 3);
}
static void failed_source_frame_refuses(void){
    setup(); g_fail_from = 0;
    assert(ui_set_source_mode(1) < 0 && session_source_mode() == 0 && toasted("Couldn't switch mode"));
    g_fail_from = -1; g_n = 0; g_ntoast = 0;
    g_fail_from = 1;
    assert(ui_set_source_mode(1) < 0 && session_source_mode() == 0 && toasted("Couldn't switch mode"));
    assert(outroute_route() == OUT_INTERNAL);
}
static void boot_restore_replays_the_saved_mode(void){
    setup(); cfg_set_int("src_mode", 1);
    modes_output_boot_restore();
    run(14000); assert(g_n == 0);
    run(2000);
    const char *want[] = { R6, G2, W1 };
    expect_frames("restore", want, 3);
    assert(session_source_mode() == 1 && toasted("Restoring USB DAC mode..."));
}
static void boot_restore_skips_usb_audio_with_external_power(void){
    setup(); usb_card(1); cfg_set_int("usb_audio_on", 1); g_power = 1;
    modes_output_boot_restore();
    run(130000);
    assert(g_n == 0 && !outroute_busy() && outroute_route() == OUT_INTERNAL);
    assert(toasted("USB Audio not restored - charger connected") && !toasted("Restoring USB Audio..."));
    assert(cfg_get_int("usb_audio_on", -1) == 1);
}
static void boot_restore_skips_usb_audio_when_power_is_unreadable(void){
    setup(); usb_card(1); cfg_set_int("usb_audio_on", 1); g_power = -1;
    modes_output_boot_restore();
    run(130000);
    assert(g_n == 0 && !outroute_busy() && outroute_route() == OUT_INTERNAL);
    assert(!toasted("Restoring USB Audio...") && cfg_get_int("usb_audio_on", -1) == 1);
}
static void boot_restore_replays_usb_audio_without_external_power(void){
    setup(); usb_card(1); cfg_set_int("usb_audio_on", 1); g_power = 0;
    modes_output_boot_restore();
    run(14000); assert(g_n == 0);
    run(2700);
    const char *want[] = { R3, G5, W8 };
    expect_frames("restore USB Audio", want, 3);
    assert(toasted("Restoring USB Audio...") && outroute_route() == OUT_USB);
}
static long real_ms(void){ struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L; }
static void working_mode_local_from_usb_audio_takes_the_ordered_exit(void){
    setup(); usb_card(1); g_playing = 1;
    outroute_set(OUT_USB); cfg_set_int("usb_audio_on", 1);
    assert(ui_set_source_mode(0) == 0);
    assert(g_n == 1 && !strcmp(g_log[0], PAUSE) && !g_playing && outroute_busy());
    run(300); assert(g_n == 1);
    long t0 = real_ms();
    run(500);
    long took = real_ms() - t0;
    const char *want[] = { PAUSE, R6, G0, W8 };
    expect_frames("Local from USB Audio", want, 4);
    assert(took >= 60 && took < 400);
    assert(!g_playing && outroute_route() == OUT_INTERNAL && session_source_mode() == 0 && !outroute_busy());
    assert(cfg_get_int("usb_audio_on", -1) == 0);
}
static void working_mode_local_from_usb_audio_waits_for_quiet(void){
    setup(); usb_card(1); g_playing = 1; outroute_set(OUT_USB);
    assert(ui_set_source_mode(0) == 0);
    g_playing = 1;
    run(3200);
    assert(idx(R6, 0) < 0 && idx(G0, 0) < 0 && toasted("Player is busy - try again"));
    assert(outroute_route() == OUT_USB && !outroute_busy());
}
static void working_mode_local_from_usb_audio_stops_when_the_player_restarts(void){
    setup(); usb_card(1); g_playing = 1; outroute_set(OUT_USB);
    assert(ui_set_source_mode(0) == 0);
    g_gen++;
    run(1000);
    assert(toasted("Player restarted - try again") && idx(R6, 0) < 0 && idx(G0, 0) < 0 && !outroute_busy());
}
static void working_mode_local_from_usb_audio_honours_admission(void){
    setup(); usb_card(1); outroute_set(OUT_USB); g_blocked = "Player is busy - try again";
    assert(ui_set_source_mode(0) < 0 && g_n == 0 && toasted("Player is busy - try again"));
    assert(outroute_route() == OUT_USB && !outroute_busy());
}
static void working_mode_local_off_usb_audio_stays_direct(void){
    setup(); session_set_source_mode(2);
    assert(ui_set_source_mode(0) == 0);
    const char *want[] = { R6, G0, W8 };
    expect_frames("direct Local", want, 3);
    assert(!outroute_busy() && session_source_mode() == 0);
    g_n = 0;
    assert(ui_set_source_mode(0) == 0);
    expect_frames("direct Local again", want, 3);
}

static void usb_debug_from_local_runs_the_script_and_sends_no_player_frames(void){
    setup();
    assert(ui_set_source_mode(SRCSWITCH_MODE_USB_DEBUG) == 0);
    assert(g_nspawn == 1 && !strcmp(g_spawned[0], "usb-on") && usbdbg_state() == USBDBG_STARTING);
    assert(modes_source_switch_busy() && usbdbg_active() && usbdbg_busy());
    assert(ui_set_source_mode(3) < 0 && g_n == 0);
    run(1900); assert(usbdbg_state() == USBDBG_STARTING);
    run(300);
    assert(usbdbg_state() == USBDBG_ON && !modes_source_switch_busy() && usbdbg_active() && !usbdbg_busy());
    assert(g_n == 0 && session_source_mode() == 0 && outroute_route() == OUT_INTERNAL);
    assert(toasted("USB Debug is on") && evented(SRCSWITCH_EV_CHANGED));
    assert(cfg_get_int("src_mode", -1) == -1 && cfg_get_int("usb_audio_on", -1) == -1);
}
static void usb_debug_is_not_restored_at_boot(void){
    setup();
    assert(ui_set_source_mode(SRCSWITCH_MODE_USB_DEBUG) == 0);
    run(2200);
    assert(usbdbg_state() == USBDBG_ON);
    assert(cfg_get_int("src_mode", -1) == -1 && session_saved_source() == 0 && outroute_saved_usb_audio() == 0);
}
static void usb_debug_from_usb_dac_leaves_the_dac_first(void){
    setup(); session_set_source_mode(1); g_attached = 1; g_gadget = 1;
    assert(ui_set_source_mode(SRCSWITCH_MODE_USB_DEBUG) == 0);
    g_gadget = 0; run(2000);
    const char *s1[] = { G0, R6, G0, W8 };
    expect_frames("exit + Local", s1, 4);
    assert(session_source_mode() == 0 && g_nspawn == 0 && srcswitch_via_local_pending());
    run(2400); assert(g_nspawn == 0);
    run(300);
    assert(g_nspawn == 1 && !strcmp(g_spawned[0], "usb-on") && !srcswitch_via_local_pending());
    run(2200);
    assert(usbdbg_state() == USBDBG_ON && g_n == 4 && session_source_mode() == 0);
}
static void usb_debug_from_usb_dac_with_a_slow_exit(void){
    setup(); session_set_source_mode(1); g_attached = 1; g_gadget = 1;
    assert(ui_set_source_mode(SRCSWITCH_MODE_USB_DEBUG) == 0);
    run(14000); assert(g_nspawn == 0 && modes_source_switch_busy());
    g_gadget = 0; run(1800);
    const char *s1[] = { G0, R6, G0, W8 };
    expect_frames("slow exit + Local", s1, 4);
    run(3500);
    assert(g_nspawn == 1 && !strcmp(g_spawned[0], "usb-on") && !evented(SRCSWITCH_EV_ABANDONED));
    run(2200);
    assert(usbdbg_state() == USBDBG_ON && !toasted("Couldn't return to Local - mode not changed"));
}
static void usb_debug_from_usb_audio_returns_to_internal_first(void){
    setup(); usb_card(1);
    outroute_set(OUT_USB);
    assert(ui_set_source_mode(SRCSWITCH_MODE_USB_DEBUG) == 0);
    assert(g_n == 0 && g_nspawn == 0 && toasted("Leaving USB Audio..."));
    run(1000);
    const char *internal[] = { R6, G0, W8 };
    expect_frames("route to internal", internal, 3);
    assert(g_nspawn == 0);
    run(2500);
    assert(g_nspawn == 1 && outroute_route() == OUT_INTERNAL);
    run(2200);
    assert(usbdbg_state() == USBDBG_ON && g_n == 3);
}
static void usb_debug_is_refused_while_a_stock_gadget_exists(void){
    setup(); g_dbg_stock = 1;
    assert(ui_set_source_mode(SRCSWITCH_MODE_USB_DEBUG) < 0);
    assert(g_nspawn == 0 && g_n == 0 && toasted("Leave USB DAC or USB Storage first") && usbdbg_state() == USBDBG_OFF);
}
static void usb_debug_start_failure_toasts_and_cleans_up(void){
    setup(); g_on_rc = 3; g_on_leaves = 1;
    assert(ui_set_source_mode(SRCSWITCH_MODE_USB_DEBUG) == 0);
    run(2200);
    assert(toasted("No USB controller found") && usbdbg_state() == USBDBG_STOPPING);
    assert(spawned("usb-off", 0) == 1);
    run(2200);
    assert(usbdbg_state() == USBDBG_OFF && !g_dbg_present && !modes_source_switch_busy() && g_n == 0);
}
static void usb_debug_start_with_an_old_script_says_so(void){
    setup(); g_on_rc = 1;
    assert(ui_set_source_mode(SRCSWITCH_MODE_USB_DEBUG) == 0);
    run(2200);
    assert(toasted("USB Debug needs a newer diskOS image") && usbdbg_state() == USBDBG_OFF && g_nspawn == 1);
}
static void usb_debug_start_that_never_finishes_is_aborted(void){
    setup(); g_job_never = 1;
    assert(ui_set_source_mode(SRCSWITCH_MODE_USB_DEBUG) == 0);
    run(44000); assert(usbdbg_state() == USBDBG_STARTING && g_dbg_aborts == 0);
    run(1200);
    assert(g_dbg_aborts == 1 && toasted("USB Debug timed out") && usbdbg_state() == USBDBG_OFF && g_nspawn == 1);
}
static void usb_debug_on_twice_is_refused(void){
    usb_debug_on();
    assert(ui_set_source_mode(SRCSWITCH_MODE_USB_DEBUG) < 0 && g_nspawn == 0 && toasted("USB Debug is already on"));
}
static void usb_debug_to_local_stops_the_gadget_and_sends_no_frames(void){
    usb_debug_on();
    assert(ui_set_source_mode(0) == 0);
    assert(g_nspawn == 1 && !strcmp(g_spawned[0], "usb-off") && usbdbg_state() == USBDBG_STOPPING);
    assert(toasted("Leaving USB Debug...") && modes_source_switch_busy() && srcswitch_via_local_pending());
    run(1900); assert(usbdbg_state() == USBDBG_STOPPING);
    run(300);
    assert(usbdbg_state() == USBDBG_OFF && modes_source_switch_busy());
    run(600); assert(modes_source_switch_busy() && !toasted("USB Debug is off"));
    run(400);
    assert(!modes_source_switch_busy() && !srcswitch_via_local_pending() && toasted("USB Debug is off"));
    assert(g_n == 0 && session_source_mode() == 0 && evented(SRCSWITCH_EV_SETTLE_RESTART) && !evented(SRCSWITCH_EV_ABANDONED));
}
static void usb_debug_to_usb_dac_switches_only_after_the_gadget_is_gone(void){
    usb_debug_on();
    assert(ui_set_source_mode(1) == 0);
    run(2000); assert(usbdbg_state() == USBDBG_OFF && g_n == 0);
    run(900); assert(g_n == 0);
    run(300);
    const char *want[] = { R6, G2, W1 };
    expect_frames("USB DAC after USB Debug", want, 3);
    assert(session_source_mode() == 1 && !modes_source_switch_busy() && !g_dbg_present);
}
static void usb_debug_to_usb_storage_exports_only_after_the_gadget_is_gone(void){
    usb_debug_on();
    assert(ui_set_source_mode(3) == 0);
    run(2000); assert(usbdbg_state() == USBDBG_OFF && g_n == 0 && !g_dbg_present);
    run(1300);
    assert(session_source_mode() == 3 && sd_switch_pending());
    run(200);
    const char *want[] = { R6, G1, W8 };
    expect_frames("storage after USB Debug", want, 3);
    assert(idx(G1, 0) >= 0 && !g_dbg_present);
}
static void usb_debug_to_bluetooth_receiving_is_ordered_too(void){
    usb_debug_on();
    assert(ui_set_source_mode(2) == 0);
    run(2000); assert(g_n == 0);
    run(1300);
    assert(session_source_mode() == 2 && idx("0657000C0006", 0) > 0 && !g_dbg_present);
}
static void usb_debug_stop_failure_abandons_and_stays_on(void){
    usb_debug_on(); g_off_rc = 1;
    assert(ui_set_source_mode(1) == 0);
    run(2200);
    assert(usbdbg_state() == USBDBG_ON && toasted("Couldn't stop USB Debug") && evented(SRCSWITCH_EV_ABANDONED));
    assert(!modes_source_switch_busy() && g_n == 0 && session_source_mode() == 0 && g_dbg_bound);
    assert(!srcswitch_via_local_pending());
}
static void usb_debug_stop_that_never_finishes_is_aborted(void){
    usb_debug_on(); g_job_never = 1;
    assert(ui_set_source_mode(0) == 0);
    run(30000); assert(usbdbg_state() == USBDBG_STOPPING && g_dbg_aborts == 0);
    run(300);
    assert(g_dbg_aborts == 1 && usbdbg_state() == USBDBG_ON && evented(SRCSWITCH_EV_ABANDONED));
}
static void usb_debug_blocks_the_usb_audio_route_but_not_the_others(void){
    usb_debug_on(); usb_card(1);
    assert(outroute_pick(OUT_USB, OUTROUTE_MODE) < 0);
    assert(toasted("Leave USB Debug first") && g_n == 0 && !outroute_busy());
    assert(outroute_pick(OUT_SPDIF, OUTROUTE_SETTING) == 0);
}
static void usb_debug_boot_usb_audio_restore_is_refused_while_on(void){
    setup(); usb_card(1); cfg_set_int("usb_audio_on", 1); g_dbg_bound = 1;
    srcswitch_init(); assert(usbdbg_state() == USBDBG_ON);
    modes_output_boot_restore();
    run(17000);
    assert(g_n == 0 && outroute_route() == OUT_INTERNAL && toasted("Leave USB Debug first"));
}
static void usb_debug_adopts_a_gadget_that_is_already_bound(void){
    setup(); g_dbg_bound = 1; g_dbg_present = 1;
    srcswitch_init();
    assert(usbdbg_state() == USBDBG_ON && usbdbg_active());
    assert(ui_set_source_mode(SRCSWITCH_MODE_USB_DEBUG) < 0 && toasted("USB Debug is already on"));
    assert(ui_set_source_mode(0) == 0 && g_nspawn == 1 && !strcmp(g_spawned[0], "usb-off"));
}
static void usb_debug_adopts_a_gadget_started_from_outside(void){
    setup();
    assert(usbdbg_state() == USBDBG_OFF);
    g_dbg_bound = 1; g_dbg_present = 1; g_dbg_host = 1;
    run(1200);
    assert(usbdbg_state() == USBDBG_ON && usbdbg_host() && evented(SRCSWITCH_EV_CHANGED) && g_nspawn == 0);
    assert(ui_set_source_mode(0) == 0 && g_nspawn == 1 && !strcmp(g_spawned[0], "usb-off"));
}
static void usb_debug_noticing_an_outside_stop(void){
    usb_debug_on();
    g_dbg_bound = 0; g_dbg_present = 0;
    run(1200);
    assert(usbdbg_state() == USBDBG_OFF && evented(SRCSWITCH_EV_CHANGED) && !modes_source_switch_busy());
}
static void usb_debug_tracks_the_host_while_on(void){
    usb_debug_on();
    assert(!usbdbg_host());
    g_dbg_host = 1; run(1200);
    assert(usbdbg_host() && evented(SRCSWITCH_EV_CHANGED));
    g_nev = 0; g_dbg_host = 0; run(1200);
    assert(!usbdbg_host() && evented(SRCSWITCH_EV_CHANGED));
}
static void usb_debug_does_not_disturb_local_playback(void){
    usb_debug_on(); g_playing = 1;
    run(3000);
    assert(g_n == 0 && g_playing && usbdbg_state() == USBDBG_ON && session_source_mode() == 0);
}

static void in_usb_storage(void){
    setup();
    assert(ui_set_source_mode(3) == 0);
    run(200);
    const char *want[] = { R6, G1, W8 };
    expect_frames("export", want, 3);
    g_host_confirmed = 1; g_mounted = 0;
    run(100);
    assert(sd_host_owned() && session_source_mode() == 3 && !sd_switch_pending());
    g_n = 0; g_ntoast = 0; g_nev = 0;
}
static void relaunch(void){
    g_n = 0; g_ntoast = 0; g_nev = 0; g_nspawn = 0;
    outroute_init(&renv);
    modes_output_boot_restore();
}
static void leave_storage_to(int mode){
    in_usb_storage();
    assert(ui_set_source_mode(mode) == 0);
    assert(cfg_get_int(SRC_PENDING, 0) == mode && toasted("Leaving USB Storage...") && srcswitch_via_local_pending());
    assert(modes_source_switch_busy() && sd_switch_pending() && g_restarts == 0);
    const char *local[] = { R6, G0, W8 };
    expect_frames("return to Local only", local, 3);
    g_mounted = 1; g_host_confirmed = 0;
    run(100);
    assert(g_restarts == 1 && !sd_switch_pending() && session_source_mode() == 0 && !srcswitch_via_local_pending());
    assert(g_n == 3 && session_saved_source() == 0);
    relaunch();
    assert(modes_source_switch_busy() && srcswitch_via_local_pending() && cfg_get_int(SRC_PENDING, -1) == 0);
    run(14000);
    assert(g_n == 0 && g_nspawn == 0 && outroute_route() == OUT_INTERNAL);
}

static void usb_dac_to_bluetooth_with_a_host_leaves_the_dac_then_local(void){
    setup(); session_set_source_mode(1); g_attached = 1; g_gadget = 1;
    assert(ui_set_source_mode(2) == 0);
    const char *g0[] = { G0 };
    expect_frames("exit starts with 0642 0", g0, 1);
    g_gadget = 0; run(2000);
    const char *s1[] = { G0, R6, G0, W8 };
    expect_frames("exit + Local", s1, 4);
    assert(session_source_mode() == 0 && srcswitch_via_local_pending());
    run(2400); assert(g_n == 4);
    run(300);
    const char *s2[] = { G0, R6, G0, W8, R6, B0, G0, W6 };
    expect_frames("then Bluetooth Receiving", s2, 8);
    assert(session_source_mode() == 2 && !modes_source_switch_busy() && toasted("Switching to Bluetooth receiving"));
    assert(!evented(SRCSWITCH_EV_ABANDONED) && cfg_get_int("src_mode", -1) == 2);
}
static void usb_dac_to_bluetooth_without_a_host_goes_via_local(void){
    setup(); session_set_source_mode(1);
    assert(ui_set_source_mode(2) == 0);
    const char *s1[] = { R6, G0, W8 };
    expect_frames("Local first", s1, 3);
    assert(toasted("Leaving USB DAC...") && session_source_mode() == 0 && srcswitch_via_local_pending());
    run(2800); assert(g_n == 3);
    run(400);
    const char *s2[] = { R6, G0, W8, R6, B0, G0, W6 };
    expect_frames("then Bluetooth Receiving", s2, 7);
    assert(session_source_mode() == 2 && !srcswitch_via_local_pending());
}
static void usb_dac_to_storage_without_a_host_goes_via_local(void){
    setup(); session_set_source_mode(1);
    assert(ui_set_source_mode(3) == 0);
    run(3300);
    assert(session_source_mode() == 3 && sd_switch_pending());
    run(200);
    const char *want[] = { R6, G0, W8, R6, G1, W8 };
    expect_frames("Local then storage", want, 6);
}
static void usb_dac_to_usb_audio_goes_via_local_then_picks_usb(void){
    setup(); usb_card(1); session_set_source_mode(1);
    assert(ui_set_source_mode(SRCSWITCH_MODE_USB_AUDIO) == 0);
    const char *s1[] = { R6, G0, W8 };
    expect_frames("Local first", s1, 3);
    assert(outroute_route() == OUT_INTERNAL && session_source_mode() == 0 && !toasted("Return to local playback first"));
    run(3300);
    assert(outroute_busy());
    run(1000); assert(g_n == 6);
    run(1500);
    const char *s2[] = { R6, G0, W8, R3, G5, W8 };
    expect_frames("then USB Audio", s2, 6);
    assert(outroute_route() == OUT_USB && !modes_source_switch_busy() && !srcswitch_via_local_pending());
    assert(toasted("Switching to USB audio output") && cfg_get_int("usb_audio_on", -1) == 1);
}
static void bluetooth_receiving_to_usb_dac_goes_via_local(void){
    setup(); session_set_source_mode(2);
    assert(ui_set_source_mode(1) == 0);
    const char *s1[] = { R6, G0, W8 };
    expect_frames("Local first", s1, 3);
    assert(toasted("Leaving Bluetooth Receiving...") && session_source_mode() == 0 && modes_source_switch_busy());
    assert(ui_set_source_mode(3) < 0 && toasted("Switching..."));
    run(2800); assert(g_n == 3);
    run(400);
    const char *s2[] = { R6, G0, W8, R6, G2, W1 };
    expect_frames("then USB DAC", s2, 6);
    assert(session_source_mode() == 1 && !modes_source_switch_busy() && toasted("Switching to USB DAC"));
    assert(evented(SRCSWITCH_EV_SETTLE_RESTART) && !evented(SRCSWITCH_EV_ABANDONED));
}
static void bluetooth_receiving_to_storage_goes_via_local(void){
    setup(); session_set_source_mode(2);
    assert(ui_set_source_mode(3) == 0 && session_source_mode() == 0);
    run(3300);
    assert(session_source_mode() == 3 && sd_switch_pending() && !srcswitch_via_local_pending());
    run(200);
    const char *want[] = { R6, G0, W8, R6, G1, W8 };
    expect_frames("Local then storage", want, 6);
}
static void bluetooth_receiving_to_usb_audio_goes_via_local_then_picks_usb(void){
    setup(); usb_card(1); session_set_source_mode(2);
    assert(ui_set_source_mode(SRCSWITCH_MODE_USB_AUDIO) == 0);
    const char *s1[] = { R6, G0, W8 };
    expect_frames("Local first", s1, 3);
    run(3300 + 1500);
    const char *s2[] = { R6, G0, W8, R3, G5, W8 };
    expect_frames("then USB Audio", s2, 6);
    assert(outroute_route() == OUT_USB && session_source_mode() == 0 && !modes_source_switch_busy());
}
static void bluetooth_receiving_to_usb_debug_goes_via_local(void){
    setup(); session_set_source_mode(2);
    assert(ui_set_source_mode(SRCSWITCH_MODE_USB_DEBUG) == 0);
    const char *s1[] = { R6, G0, W8 };
    expect_frames("Local first", s1, 3);
    assert(g_nspawn == 0);
    run(3300);
    assert(g_nspawn == 1 && !strcmp(g_spawned[0], "usb-on"));
    run(2200);
    assert(usbdbg_state() == USBDBG_ON && session_source_mode() == 0 && g_n == 3);
}
static void bluetooth_receiving_to_itself_stays_direct(void){
    setup(); session_set_source_mode(2);
    assert(ui_set_source_mode(2) == 0 && !srcswitch_via_local_pending());
    const char *want[] = { R6, B0, G0, W6 };
    expect_frames("direct Bluetooth Receiving", want, 4);
}
static void usb_audio_row_from_local_stays_direct(void){
    setup(); usb_card(1);
    assert(ui_set_source_mode(SRCSWITCH_MODE_USB_AUDIO) == 0 && g_n == 0 && !srcswitch_via_local_pending());
    run(1700);
    const char *want[] = { R3, G5, W8 };
    expect_frames("USB Audio", want, 3);
    assert(outroute_route() == OUT_USB && session_source_mode() == 0);
}
static void usb_audio_row_from_usb_debug_leaves_the_gadget_first(void){
    usb_debug_on(); usb_card(1);
    assert(ui_set_source_mode(SRCSWITCH_MODE_USB_AUDIO) == 0);
    assert(g_nspawn == 1 && !strcmp(g_spawned[0], "usb-off") && toasted("Leaving USB Debug..."));
    run(2200); assert(usbdbg_state() == USBDBG_OFF && g_n == 0);
    run(1000);
    run(1500);
    const char *want[] = { R3, G5, W8 };
    expect_frames("USB Audio after USB Debug", want, 3);
    assert(outroute_route() == OUT_USB && !g_dbg_present);
}
static void usb_audio_row_is_refused_by_admission_not_by_the_mode(void){
    setup(); usb_card(1); session_set_source_mode(2); g_blocked = "Player is busy - try again";
    assert(ui_set_source_mode(SRCSWITCH_MODE_USB_AUDIO) == 0);
    run(3300);
    assert(toasted("Player is busy - try again") && outroute_route() == OUT_INTERNAL && !modes_source_switch_busy());
    assert(session_source_mode() == 0);
}
static void usb_storage_to_local_is_unchanged(void){
    in_usb_storage();
    assert(ui_set_source_mode(0) == 0);
    assert(cfg_get_int(SRC_PENDING, 0) == 0 && !toasted("Leaving USB Storage..."));
    const char *want[] = { R6, G0, W8 };
    expect_frames("return", want, 3);
    g_mounted = 1; g_host_confirmed = 0; run(100);
    assert(g_restarts == 1 && session_source_mode() == 0);
    relaunch(); run(130000);
    assert(g_n == 0 && g_nspawn == 0 && !toasted("Couldn't continue the mode switch - pick it again"));
}
static void usb_storage_to_usb_dac_returns_to_local_then_enters_it(void){
    leave_storage_to(1);
    run(1500);
    const char *want[] = { R6, G2, W1 };
    expect_frames("USB DAC after the restart", want, 3);
    assert(session_source_mode() == 1 && !modes_source_switch_busy() && toasted("Switching to USB DAC"));
}
static void usb_storage_to_bluetooth_returns_to_local_then_enters_it(void){
    leave_storage_to(2);
    run(1500);
    const char *want[] = { R6, B0, G0, W6 };
    expect_frames("Bluetooth Receiving after the restart", want, 4);
    assert(session_source_mode() == 2 && !modes_source_switch_busy());
}
static void usb_storage_to_usb_debug_returns_to_local_then_starts_it(void){
    leave_storage_to(SRCSWITCH_MODE_USB_DEBUG);
    run(1500);
    assert(g_n == 0 && g_nspawn == 1 && !strcmp(g_spawned[0], "usb-on"));
    run(2200);
    assert(usbdbg_state() == USBDBG_ON && session_source_mode() == 0);
}
static void usb_storage_to_usb_audio_returns_to_local_then_picks_usb(void){
    usb_card(1);
    leave_storage_to(SRCSWITCH_MODE_USB_AUDIO);
    usb_card(1);
    run(1500);
    run(1500);
    const char *want[] = { R3, G5, W8 };
    expect_frames("USB Audio after the restart", want, 3);
    assert(outroute_route() == OUT_USB && !modes_source_switch_busy());
}
static void usb_storage_target_waits_for_admission_after_the_restart(void){
    usb_card(1);
    leave_storage_to(SRCSWITCH_MODE_USB_AUDIO);
    g_admit = "Player is starting - try again";
    run(30000);
    assert(g_n == 0 && modes_source_switch_busy());
    g_admit = NULL;
    usb_card(1);
    run(3000);
    const char *want[] = { R3, G5, W8 };
    expect_frames("USB Audio once admitted", want, 3);
}
static void usb_storage_target_is_dropped_when_admission_never_comes(void){
    usb_card(1);
    leave_storage_to(SRCSWITCH_MODE_USB_AUDIO);
    g_admit = "Player is starting - try again";
    run(125000);
    assert(g_n == 0 && !modes_source_switch_busy() && toasted("Couldn't continue the mode switch - pick it again"));
    assert(outroute_route() == OUT_INTERNAL && session_source_mode() == 0);
}
static void usb_storage_target_is_dropped_when_the_source_is_not_local(void){
    leave_storage_to(1);
    session_set_source_mode(2);
    run(2000);
    assert(g_n == 0 && !modes_source_switch_busy() && session_source_mode() == 2);
}
static void usb_storage_target_is_one_shot(void){
    leave_storage_to(1);
    run(1500);
    assert(g_n == 3 && cfg_get_int(SRC_PENDING, -1) == 0);
    relaunch();
    run(130000);
    assert(g_n == 0 && !modes_source_switch_busy());
}
static void usb_storage_failed_return_request_keeps_no_target(void){
    in_usb_storage();
    g_fail_from = 0;
    assert(ui_set_source_mode(2) < 0);
    assert(cfg_get_int(SRC_PENDING, -1) == 0 && !srcswitch_via_local_pending());
    relaunch();
    run(130000);
    assert(!modes_source_switch_busy());
}
static void usb_storage_return_with_a_target_refuses_a_second_request(void){
    in_usb_storage();
    assert(ui_set_source_mode(1) == 0);
    g_n = 0;
    assert(ui_set_source_mode(2) < 0 && toasted("Storage is switching") && cfg_get_int(SRC_PENDING, 0) == 1);
}
static void a_stale_pending_value_is_ignored(void){
    setup(); cfg_set_int(SRC_PENDING, 9);
    modes_output_boot_restore();
    assert(!modes_source_switch_busy() && cfg_get_int(SRC_PENDING, -1) == 0);
    run(130000);
    assert(g_n == 0 && !toasted("Couldn't continue the mode switch - pick it again"));
}

static void scenario(const char *name, void (*fn)(void)){
    fflush(stdout);
    pid_t p = fork();
    if(p == 0){ fn(); _exit(0); }
    int st = 0; waitpid(p, &st, 0);
    if(!WIFEXITED(st) || WEXITSTATUS(st) != 0){ fprintf(stderr, "FAIL %s\n", name); exit(1); }
    printf("  ok %s\n", name);
}
#define S(f) scenario(#f, f)
static void a_source_switch_reapplies_the_audio_settings(void){
    setup();
    assert(ui_set_source_mode(SRCSWITCH_MODE_USB_DAC) == 0);
    run(1900); assert(g_reapplied == 0);
    run(200); assert(g_reapplied == 1);
}
static void returning_to_local_reapplies_the_audio_settings(void){
    setup(); session_set_source_mode(SRCSWITCH_MODE_USB_DAC);
    assert(ui_set_source_mode(SRCSWITCH_MODE_LOCAL) == 0);
    run(1900); assert(g_reapplied == 0);
    run(200); assert(g_reapplied == 1);
}
static void status_reports_the_transaction_and_the_landed_mode(void){
    setup(); g_detected = 1;
    assert(ui_set_source_mode(SRCSWITCH_MODE_USB_DAC) == 0);
    srcswitch_status_t st = srcswitch_status();
    assert(st.state != SRCSWITCH_STATE_IDLE && st.from == 0 && st.to == 1 && !st.failed);
    run(300);
    assert(srcswitch_status().state == SRCSWITCH_STATE_SETTLING);
    run(300);
    st = srcswitch_status();
    assert(st.state == SRCSWITCH_STATE_IDLE && !st.failed && st.mode == 1 && !toasted("Mode didn't switch"));
}
static void status_reports_a_switch_that_did_not_land(void){
    setup(); g_detected = 0;
    assert(ui_set_source_mode(SRCSWITCH_MODE_USB_DAC) == 0);
    run(10200);
    srcswitch_status_t st = srcswitch_status();
    assert(st.state == SRCSWITCH_STATE_IDLE && st.failed && st.mode == 0 && st.to == 1);
    assert(session_source_mode() == 0);
    assert(toasted("Mode didn't switch"));
}
static void usb_dac_slow_bring_up_settles_within_the_budget(void){
    setup(); g_detected = 0;
    assert(ui_set_source_mode(SRCSWITCH_MODE_USB_DAC) == 0);
    assert(g_dac_info_resets == 1);
    run(5000);
    assert(!toasted("Mode didn't switch") && srcswitch_status().state != SRCSWITCH_STATE_IDLE);
    g_detected = 1;
    run(600);
    srcswitch_status_t st = srcswitch_status();
    assert(st.state == SRCSWITCH_STATE_IDLE && !st.failed && st.mode == 1);
    assert(!toasted("Mode didn't switch"));
}
static void usb_dac_timeout_reconciles_the_session_to_the_observed_mode(void){
    setup(); g_detected = 0;
    assert(ui_set_source_mode(SRCSWITCH_MODE_USB_DAC) == 0);
    run(9900);
    assert(session_source_mode() == 1 && !toasted("Mode didn't switch"));
    run(300);
    assert(session_source_mode() == 0 && toasted("Mode didn't switch"));
    srcswitch_status_t st = srcswitch_status();
    assert(st.state == SRCSWITCH_STATE_IDLE && st.failed && st.mode == 0 && st.to == 1);
}
static void reselecting_usb_dac_with_a_gadget_rebinds_it(void){
    setup(); session_set_source_mode(1); g_attached = 1; g_gadget = 1; g_detected = 1;
    assert(ui_set_source_mode(SRCSWITCH_MODE_USB_DAC) == 0);
    const char *g0[] = { G0 };
    expect_frames("re-select starts with 0642 0", g0, 1);
    assert(g_dac_info_resets == 1);
    assert(toasted("Leaving USB DAC... (up to 20 s)") && modes_source_switch_busy());
    run(5000); assert(g_n == 1 && session_source_mode() == 1);
    g_gadget = 0; run(100);
    run(1300); assert(g_n == 1 && modes_source_switch_busy());
    run(200);
    const char *all[] = { G0, R6, G2, W1 };
    expect_frames("then re-bind USB DAC", all, 4);
    assert(session_source_mode() == 1 && !modes_source_switch_busy());
    assert(g_dac_info_resets == 2 && !toasted("Mode didn't switch"));
    assert(evented(SRCSWITCH_EV_SETTLE_RESTART) && !evented(SRCSWITCH_EV_ABANDONED));
}
static void status_reports_an_overlay_row_as_the_source_mode(void){
    setup();
    assert(ui_set_source_mode(SRCSWITCH_MODE_USB_DEBUG) == 0);
    run(4000);
    srcswitch_status_t st = srcswitch_status();
    assert(st.state == SRCSWITCH_STATE_IDLE && !st.failed && st.mode == 0);
    assert(usbdbg_state() == USBDBG_ON);
}
int main(void){
    S(usb_audio_to_usb_dac_via_local);
    S(usb_dac_ordered_exit);
    S(usb_dac_exit_times_out);
    S(usb_dac_to_storage_exit_then_local_then_export);
    S(host_role_never_goes_straight_to_storage);
    S(local_to_storage_is_direct);
    S(failed_leave_abandons_and_recovers);
    S(failed_step_then_retry_lands);
    S(deferred_pick_refused_is_abandoned);
    S(failed_source_frame_refuses);
    S(boot_restore_replays_the_saved_mode);
    S(boot_restore_skips_usb_audio_with_external_power);
    S(boot_restore_skips_usb_audio_when_power_is_unreadable);
    S(boot_restore_replays_usb_audio_without_external_power);
    S(working_mode_local_from_usb_audio_takes_the_ordered_exit);
    S(working_mode_local_from_usb_audio_waits_for_quiet);
    S(working_mode_local_from_usb_audio_stops_when_the_player_restarts);
    S(working_mode_local_from_usb_audio_honours_admission);
    S(working_mode_local_off_usb_audio_stays_direct);
    S(usb_debug_from_local_runs_the_script_and_sends_no_player_frames);
    S(usb_debug_is_not_restored_at_boot);
    S(usb_debug_from_usb_dac_leaves_the_dac_first);
    S(usb_debug_from_usb_dac_with_a_slow_exit);
    S(usb_debug_from_usb_audio_returns_to_internal_first);
    S(usb_debug_is_refused_while_a_stock_gadget_exists);
    S(usb_debug_start_failure_toasts_and_cleans_up);
    S(usb_debug_start_with_an_old_script_says_so);
    S(usb_debug_start_that_never_finishes_is_aborted);
    S(usb_debug_on_twice_is_refused);
    S(usb_debug_to_local_stops_the_gadget_and_sends_no_frames);
    S(usb_debug_to_usb_dac_switches_only_after_the_gadget_is_gone);
    S(usb_debug_to_usb_storage_exports_only_after_the_gadget_is_gone);
    S(usb_debug_to_bluetooth_receiving_is_ordered_too);
    S(usb_debug_stop_failure_abandons_and_stays_on);
    S(usb_debug_stop_that_never_finishes_is_aborted);
    S(usb_debug_blocks_the_usb_audio_route_but_not_the_others);
    S(usb_debug_boot_usb_audio_restore_is_refused_while_on);
    S(usb_debug_adopts_a_gadget_that_is_already_bound);
    S(usb_debug_adopts_a_gadget_started_from_outside);
    S(usb_debug_noticing_an_outside_stop);
    S(usb_debug_tracks_the_host_while_on);
    S(usb_debug_does_not_disturb_local_playback);
    S(usb_dac_to_bluetooth_with_a_host_leaves_the_dac_then_local);
    S(usb_dac_to_bluetooth_without_a_host_goes_via_local);
    S(usb_dac_to_storage_without_a_host_goes_via_local);
    S(usb_dac_to_usb_audio_goes_via_local_then_picks_usb);
    S(bluetooth_receiving_to_usb_dac_goes_via_local);
    S(bluetooth_receiving_to_storage_goes_via_local);
    S(bluetooth_receiving_to_usb_audio_goes_via_local_then_picks_usb);
    S(bluetooth_receiving_to_usb_debug_goes_via_local);
    S(bluetooth_receiving_to_itself_stays_direct);
    S(usb_audio_row_from_local_stays_direct);
    S(usb_audio_row_from_usb_debug_leaves_the_gadget_first);
    S(usb_audio_row_is_refused_by_admission_not_by_the_mode);
    S(usb_storage_to_local_is_unchanged);
    S(usb_storage_to_usb_dac_returns_to_local_then_enters_it);
    S(usb_storage_to_bluetooth_returns_to_local_then_enters_it);
    S(usb_storage_to_usb_debug_returns_to_local_then_starts_it);
    S(usb_storage_to_usb_audio_returns_to_local_then_picks_usb);
    S(usb_storage_target_waits_for_admission_after_the_restart);
    S(usb_storage_target_is_dropped_when_admission_never_comes);
    S(usb_storage_target_is_dropped_when_the_source_is_not_local);
    S(usb_storage_target_is_one_shot);
    S(usb_storage_failed_return_request_keeps_no_target);
    S(usb_storage_return_with_a_target_refuses_a_second_request);
    S(a_stale_pending_value_is_ignored);
    S(a_source_switch_reapplies_the_audio_settings);
    S(returning_to_local_reapplies_the_audio_settings);
    S(status_reports_the_transaction_and_the_landed_mode);
    S(status_reports_a_switch_that_did_not_land);
    S(usb_dac_slow_bring_up_settles_within_the_budget);
    S(usb_dac_timeout_reconciles_the_session_to_the_observed_mode);
    S(reselecting_usb_dac_with_a_gadget_rebinds_it);
    S(status_reports_an_overlay_row_as_the_source_mode);
    puts("srcswitch_test: ok");
    return 0;
}
