/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#include "restart.h"
#include "cardclose.h"
#include "musicdb.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>

static uint32_t g_now;
static int g_drained, g_quiesced, g_unqueued, g_stopped, g_killed;
static int g_flash_rc, g_rebooted, g_unmounted, g_unmount_rc;
static pid_t g_clock = 900;
static char g_spawned[8][16];
static int g_nspawn, g_ntoast;
static char g_toast[8][96];
static char g_order[8];
static int g_norder;
static int g_checkpoints, g_spawn_at_checkpoint, g_quiesced_at_checkpoint;
static struct { pid_t pid; int running, status; } g_child;

static void order(char c){
    assert(g_norder < 7);
    g_order[g_norder++] = c;
    g_order[g_norder] = 0;
}
static uint32_t env_now(void){ return g_now; }
static int env_drained(void){ return g_drained; }
static void env_quiesce(void){ g_quiesced++; }
static void env_unquiesce(void){ g_unqueued++; }
static void env_stop(void){ g_stopped++; }
static pid_t env_clock(void){ return g_clock; }
static pid_t env_spawn(const char *cmd){
    assert(g_nspawn < 8);
    snprintf(g_spawned[g_nspawn++], sizeof g_spawned[0], "%s", cmd);
    g_child.pid = 901; g_child.running = 1; g_child.status = 0;
    return g_child.pid;
}
static int env_wait(pid_t pid, int *status){
    assert(pid == g_child.pid);
    if(g_child.running) return 0;
    *status = g_child.status;
    return (int)pid;
}
static void env_kill(pid_t pid){ (void)pid; g_killed++; }
static int env_flash(void){ order('F'); return g_flash_rc; }
static int env_unmount(void){ order('U'); g_unmounted++; return g_unmount_rc; }
static int env_reboot(void){ order('R'); g_rebooted++; return 1; }
static void env_toast(const char *s){
    assert(g_ntoast < 8);
    snprintf(g_toast[g_ntoast++], sizeof g_toast[0], "%s", s);
}

static const struct restart_env env = {
    .now = env_now, .card_drained = env_drained,
    .quiesce_begin = env_quiesce, .quiesce_end = env_unquiesce,
    .stop_readers = env_stop, .save_clock = env_clock,
    .spawn = env_spawn, .wait = env_wait, .kill = env_kill,
    .flash_arm = env_flash, .reboot = env_reboot, .unmount_card = env_unmount, .toast = env_toast,
};

static int g_foreign_kills;
static int foreign_drained(void){ return 1; }
static int foreign_sync_start(void){ return 0; }
static int foreign_sync_poll(void){ return 0; }
static void foreign_sync_kill(void){ g_foreign_kills++; }
static uint32_t foreign_now(void){ return g_now; }
static const struct cardclose_ops foreign_ops = {
    .drained = foreign_drained, .sync_start = foreign_sync_start, .sync_poll = foreign_sync_poll,
    .sync_kill = foreign_sync_kill, .unmount = NULL, .now = foreign_now,
};

static void setup(void){
    cardclose_abort();
    g_now = 1000; g_drained = 0; g_quiesced = g_unqueued = g_stopped = g_killed = 0;
    g_flash_rc = 0; g_rebooted = 0; g_clock = 900;
    g_unmounted = 0; g_unmount_rc = 0;
    g_nspawn = g_ntoast = g_norder = 0; memset(g_order, 0, sizeof g_order);
    g_checkpoints = g_spawn_at_checkpoint = g_quiesced_at_checkpoint = 0;
    memset(&g_child, 0, sizeof g_child);
    restart_set_env(&env);
}
void mdb_checkpoint(void){
    g_checkpoints++;
    g_spawn_at_checkpoint = g_nspawn;
    g_quiesced_at_checkpoint = g_quiesced;
}
static void run(int ms){ for(int t = 0; t < ms; t += 100){ g_now += 100; restart_tick(); } }
static int toasted(const char *s){ for(int i = 0; i < g_ntoast; i++) if(!strcmp(g_toast[i], s)) return 1; return 0; }

static void card_never_drains(void){
    setup();
    assert(restart_begin(RESTART_UI) == 0 && restart_busy());
    assert(g_quiesced == 1 && g_stopped == 1 && toasted("Restarting..."));
    assert(restart_begin(RESTART_UI) < 0);
    run(9900);
    assert(restart_busy());
    run(100);
    assert(!restart_busy() && g_unqueued == 1 && g_nspawn == 0 && !g_rebooted);
    assert(toasted("Couldn't restart - card busy, try again") && g_killed == 1);
}

static void begin_refused_while_another_machine_runs(void){
    setup();
    g_foreign_kills = 0;
    assert(cardclose_begin(&foreign_ops) == 0);
    assert(cardclose_tick() == CARD_CLOSE_SYNCING);
    assert(restart_begin(RESTART_UI) == CARDCLOSE_BUSY);
    assert(!restart_busy());
    assert(g_quiesced == 0 && g_unqueued == 0 && g_stopped == 0 && g_killed == 0);
    assert(g_checkpoints == 0 && g_nspawn == 0 && g_ntoast == 0 && !g_rebooted);
    assert(g_foreign_kills == 0);
    cardclose_abort();
    assert(g_foreign_kills == 1);
}

static void drain_sync_and_reboot(void){
    setup(); g_drained = 1;
    assert(restart_begin(RESTART_UI) == 0);
    assert(g_checkpoints == 1 && g_spawn_at_checkpoint == 0 && g_quiesced_at_checkpoint == 1);
    restart_tick();
    assert(g_nspawn == 1 && !strcmp(g_spawned[0], "sync") && restart_busy());
    assert(g_unmounted == 0);
    run(1000);
    assert(restart_busy() && !g_rebooted && g_unmounted == 0);
    g_child.running = 0; g_child.status = 0;
    restart_tick();
    assert(!restart_busy() && g_rebooted == 1 && g_unqueued == 1 && g_killed == 1);
    assert(g_unmounted == 1 && !strcmp(g_order, "UR"));
    assert(!toasted("Couldn't restart - card busy, try again"));
}

static void sync_failure_stops_the_restart(void){
    setup(); g_drained = 1;
    assert(restart_begin(RESTART_UI) == 0);
    restart_tick();
    g_child.running = 0; g_child.status = 1 << 8;
    restart_tick();
    assert(!restart_busy() && !g_rebooted && g_unqueued == 1 && g_killed == 1);
    assert(g_unmounted == 0);
    assert(toasted("Couldn't restart - card flush failed"));
}

static void sync_timeout_stops_the_restart(void){
    setup(); g_drained = 1;
    assert(restart_begin(RESTART_UI) == 0);
    restart_tick();
    run(14900);
    assert(restart_busy());
    run(100);
    assert(!restart_busy() && !g_rebooted && g_unqueued == 1);
    assert(toasted("Couldn't restart - card busy, try again"));
}

static void flash_arm_failure_stops_the_restart(void){
    setup(); g_drained = 1; g_flash_rc = -1;
    assert(restart_begin(RESTART_FLASH) == 0);
    restart_tick();
    g_child.running = 0; g_child.status = 0;
    restart_tick();
    assert(!restart_busy() && !g_rebooted && g_unqueued == 1 && g_killed == 1);
    assert(g_unmounted == 1 && !strcmp(g_order, "UF"));
    assert(toasted("Couldn't set flash mode - not restarted"));
}

static void abort_cleans_up_a_started_restart(void){
    setup(); g_drained = 0;
    assert(restart_begin(RESTART_UI) == 0);
    restart_abort("Couldn't restart - try again");
    assert(!restart_busy() && g_unqueued == 1 && g_killed == 1 && !g_rebooted);
    assert(toasted("Couldn't restart - try again"));
}
static void flash_arm_then_reboot(void){
    setup(); g_drained = 1; g_flash_rc = 0;
    assert(restart_begin(RESTART_FLASH) == 0);
    restart_tick();
    g_child.running = 0; g_child.status = 0;
    restart_tick();
    assert(!restart_busy() && g_rebooted == 1 && g_unqueued == 1);
    assert(g_unmounted == 1 && !strcmp(g_order, "UFR"));
}

static void unmount_failure_still_reboots(void){
    setup(); g_drained = 1; g_unmount_rc = -1;
    assert(restart_begin(RESTART_UI) == 0);
    restart_tick();
    g_child.running = 0; g_child.status = 0;
    restart_tick();
    assert(!restart_busy() && g_rebooted == 1 && g_unqueued == 1 && g_unmount_rc == -1);
    assert(g_unmounted == 1 && !strcmp(g_order, "UR"));
    assert(!toasted("Couldn't restart - try again") && g_ntoast == 1);
}

int main(void){
    card_never_drains();
    begin_refused_while_another_machine_runs();
    drain_sync_and_reboot();
    sync_failure_stops_the_restart();
    sync_timeout_stops_the_restart();
    flash_arm_failure_stops_the_restart();
    abort_cleans_up_a_started_restart();
    flash_arm_then_reboot();
    unmount_failure_still_reboots();
    puts("restart_test: ok");
    return 0;
}
