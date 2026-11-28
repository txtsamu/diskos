/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#include "power.h"
#include "cardclose.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint32_t g_now;
static int      g_drain;
static int      g_poll;
static int      g_start_rc;
static int      g_kills;
static int      g_qbeg;
static int      g_qend;
static int      g_unmount_rc;
static int      g_unmounted;
static int      g_nsend;
static int      g_ntoast;
static char     g_order[8];
static int      g_norder;
static char     g_last_frame[16];

static void order(char c){
    assert(g_norder < 7);
    g_order[g_norder++] = c;
    g_order[g_norder] = 0;
}
static void fake_quiesce_begin(void *c){ (void)c; g_qbeg++; }
static int  fake_drained(void *c){ (void)c; return g_drain; }
static void fake_quiesce_end(void *c){ (void)c; g_qend++; }
static int  fake_sync_start(void *c){ (void)c; return g_start_rc; }
static int  fake_sync_poll(void *c){ (void)c; return g_poll; }
static void fake_sync_kill(void *c){ (void)c; g_kills++; }
static int  fake_send(void *c, const char *f){
    (void)c;
    snprintf(g_last_frame, sizeof g_last_frame, "%s", f);
    g_nsend++;
    order('S');
    return 0;
}
static uint32_t fake_now(void *c){ (void)c; return g_now; }
static void fake_toast(void *c, const char *m){ (void)c; (void)m; g_ntoast++; }
static int  fake_unmount(void *c){ (void)c; g_unmounted++; order('U'); return g_unmount_rc; }

static const power_ops_t ops_with_unmount = {
    .quiesce_begin = fake_quiesce_begin, .drained = fake_drained, .quiesce_end = fake_quiesce_end,
    .sync_start = fake_sync_start, .sync_poll = fake_sync_poll, .sync_kill = fake_sync_kill,
    .send = fake_send, .now_ms = fake_now, .toast = fake_toast,
    .unmount_card = fake_unmount,
};
static const power_ops_t ops_without_unmount = {
    .quiesce_begin = fake_quiesce_begin, .drained = fake_drained, .quiesce_end = fake_quiesce_end,
    .sync_start = fake_sync_start, .sync_poll = fake_sync_poll, .sync_kill = fake_sync_kill,
    .send = fake_send, .now_ms = fake_now, .toast = fake_toast,
};

static void reset(void){
    cardclose_abort();
    g_now = 1000;
    g_drain = 1;
    g_poll = 1;
    g_start_rc = 0;
    g_kills = 0;
    g_qbeg = g_qend = 0;
    g_unmount_rc = 0;
    g_unmounted = g_nsend = g_ntoast = g_norder = 0;
    memset(g_order, 0, sizeof g_order);
    memset(g_last_frame, 0, sizeof g_last_frame);
}
static void run(int ms){ for(int t = 0; t < ms; t += 100){ g_now += 100; power_shutdown_tick(); } }
static void to_off(void){
    if(power_shutdown_phase() == PW_HANDOFF){
        g_now += POWER_HANDOFF_MS;
        power_shutdown_tick();
    }
    if(power_shutdown_phase() == PW_PROTECTED) power_shutdown_new_generation();
    assert(power_shutdown_phase() == PW_OFF);
}

static void failed_sync_does_not_unmount(void){
    reset();
    g_poll = -1;
    assert(power_shutdown_begin(&ops_with_unmount) == 0);
    g_ntoast = 0;
    power_shutdown_tick();
    assert(power_shutdown_phase() == PW_SYNC);
    power_shutdown_tick();
    assert(power_shutdown_phase() == PW_OFF);
    assert(g_unmounted == 0 && g_nsend == 0 && g_ntoast == 1 && g_kills == 0);
}

static void sync_success_unmounts_before_send(void){
    reset();
    assert(power_shutdown_begin(&ops_with_unmount) == 0);
    g_ntoast = 0;
    power_shutdown_tick();
    assert(power_shutdown_phase() == PW_SYNC && g_unmounted == 0);
    power_shutdown_tick();
    assert(power_shutdown_phase() == PW_HANDOFF);
    assert(g_unmounted == 1 && g_nsend == 1);
    assert(!strcmp(g_order, "US"));
    assert(!strcmp(g_last_frame, "0806000C0001"));
    assert(g_ntoast == 0);
    to_off();
}

static void unmount_failure_still_sends(void){
    reset();
    g_unmount_rc = -1;
    assert(power_shutdown_begin(&ops_with_unmount) == 0);
    g_ntoast = 0;
    power_shutdown_tick();
    power_shutdown_tick();
    assert(power_shutdown_phase() == PW_HANDOFF);
    assert(g_unmounted == 1 && g_nsend == 1);
    assert(!strcmp(g_order, "US"));
    assert(!strcmp(g_last_frame, "0806000C0001"));
    assert(g_ntoast == 0);
    to_off();
}

static void missing_unmount_still_sends(void){
    reset();
    assert(power_shutdown_begin(&ops_without_unmount) == 0);
    g_ntoast = 0;
    power_shutdown_tick();
    power_shutdown_tick();
    assert(power_shutdown_phase() == PW_HANDOFF);
    assert(g_unmounted == 0 && g_nsend == 1);
    assert(!strcmp(g_order, "S"));
    assert(!strcmp(g_last_frame, "0806000C0001"));
    to_off();
}

static void drain_timeout_waits_the_unified_deadline(void){
    reset();
    g_drain = 0;
    assert(power_shutdown_begin(&ops_with_unmount) == 0);
    g_ntoast = 0;
    power_shutdown_tick();
    assert(power_shutdown_phase() == PW_DRAIN);
    run(8000);
    assert(power_shutdown_phase() == PW_DRAIN && g_ntoast == 0);
    run(CARDCLOSE_DRAIN_MS - 8000 - 100);
    assert(power_shutdown_phase() == PW_DRAIN && g_ntoast == 0);
    run(100);
    assert(power_shutdown_phase() == PW_OFF);
    assert(g_unmounted == 0 && g_nsend == 0 && g_kills == 0 && g_ntoast == 1);
}

static void sync_timeout_kills_the_child(void){
    reset();
    g_poll = 0;
    assert(power_shutdown_begin(&ops_with_unmount) == 0);
    g_ntoast = 0;
    power_shutdown_tick();
    assert(power_shutdown_phase() == PW_SYNC);
    run(CARDCLOSE_SYNC_MS - 1000);
    assert(power_shutdown_phase() == PW_SYNC && g_kills == 0);
    run(1000);
    assert(power_shutdown_phase() == PW_OFF);
    assert(g_kills == 1 && g_unmounted == 0 && g_nsend == 0 && g_ntoast == 1);
}

static void sync_spawn_failure_bails_out(void){
    reset();
    g_start_rc = -1;
    assert(power_shutdown_begin(&ops_with_unmount) == 0);
    g_ntoast = 0;
    power_shutdown_tick();
    assert(power_shutdown_phase() == PW_OFF);
    assert(g_unmounted == 0 && g_nsend == 0 && g_kills == 0 && g_ntoast == 1);
}

static int      g_foreign_kills;
static int      foreign_drained(void){ return 1; }
static int      foreign_sync_start(void){ return 0; }
static int      foreign_sync_poll(void){ return 0; }
static void     foreign_sync_kill(void){ g_foreign_kills++; }
static uint32_t foreign_now(void){ return g_now; }
static const struct cardclose_ops foreign_ops = {
    .drained = foreign_drained, .sync_start = foreign_sync_start, .sync_poll = foreign_sync_poll,
    .sync_kill = foreign_sync_kill, .unmount = NULL, .now = foreign_now,
};

static void begin_refused_while_another_machine_runs(void){
    reset();
    g_foreign_kills = 0;
    assert(cardclose_begin(&foreign_ops) == 0);
    assert(cardclose_tick() == CARD_CLOSE_SYNCING);
    assert(power_shutdown_begin(&ops_with_unmount) == CARDCLOSE_BUSY);
    assert(power_shutdown_phase() == PW_OFF);
    assert(g_qbeg == 0 && g_qend == 0 && g_ntoast == 0 && g_nsend == 0);
    assert(g_foreign_kills == 0);
    cardclose_abort();
    assert(g_foreign_kills == 1);
}

int main(void){
    failed_sync_does_not_unmount();
    sync_success_unmounts_before_send();
    unmount_failure_still_sends();
    missing_unmount_still_sends();
    drain_timeout_waits_the_unified_deadline();
    sync_timeout_kills_the_child();
    sync_spawn_failure_bails_out();
    begin_refused_while_another_machine_runs();
    puts("power_test: ok");
    return 0;
}
