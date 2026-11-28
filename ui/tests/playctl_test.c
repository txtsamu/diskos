/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#include "playctl.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static const char *g_admit_why;
static int g_toasts;
static int g_cancel_book_resume;
static int g_disarm_book_eoc;
static int g_book_hold_off_adopt;
static int g_book_begin;
static char g_book_path[256];
static long g_book_resume;
static int g_work_mode = 2;
static int g_set_mode_calls;
static int g_set_mode_last = -1;
static int g_migrate_books = 1;
static int g_migrate_calls;
static int g_play_rc = 1;
static int g_play_calls;
static int g_play_type = -1;
static char g_play_name[256];
static int g_play_pos = -1;
static int g_play_build = -1;
static int g_reserve_slot;
static int g_clear_playreq;
static int g_playreq_pending;
static int g_queue_jump;
static int g_love_path_rc = 1;
static int g_song_id = 1;
static int g_play_pos_rc = 1;
static int g_reserved_set_book = 1;
static int g_reserved_set_playlist = 1;
static int g_reserved_player_pos = 1;
static int g_plan_materialize = 1;
static int g_plan_pos = 1;
static int g_plan_free;
static int g_artist_mode;
static int g_artist_plan;
static int g_drill_context = 1;

static void reset(void){
    g_admit_why = NULL;
    g_toasts = g_cancel_book_resume = g_disarm_book_eoc = g_book_hold_off_adopt = g_book_begin = 0;
    g_book_path[0] = 0; g_book_resume = 0;
    g_work_mode = 2;
    g_set_mode_calls = 0; g_set_mode_last = -1;
    g_migrate_books = 1; g_migrate_calls = 0;
    g_play_rc = 1; g_play_calls = 0; g_play_type = -1;
    g_play_name[0] = 0; g_play_pos = -1; g_play_build = -1;
    g_reserve_slot = g_clear_playreq = g_playreq_pending = g_queue_jump = 0;
    g_love_path_rc = 1; g_song_id = 1; g_play_pos_rc = 1;
    g_reserved_set_book = 1; g_reserved_set_playlist = 1; g_reserved_player_pos = 1;
    g_plan_materialize = 1; g_plan_pos = 1; g_plan_free = 0;
    g_artist_mode = 0; g_artist_plan = 0; g_drill_context = 1;
}

static const char *env_admit(void){ return g_admit_why; }
static void env_toast(const char *msg){ (void)msg; g_toasts++; }
static void env_cancel_book_resume(void){ g_cancel_book_resume++; }
static void env_disarm_book_eoc(void){ g_disarm_book_eoc++; }
static void env_book_hold_off_adopt(void){ g_book_hold_off_adopt++; }
static void env_book_begin(const char *path, long resume_ms){ g_book_begin++; snprintf(g_book_path, sizeof g_book_path, "%s", path); g_book_resume = resume_ms; }
static int env_work_mode(void){ return g_work_mode; }
static int env_set_play_mode(int mode){ g_set_mode_calls++; g_set_mode_last = mode; return 0; }
static int env_migrate_books(void){ g_migrate_calls++; return g_migrate_books; }
static int env_play_list(int list_type, const char *name, int pos1, int build_idx){
    g_play_calls++; g_play_type = list_type;
    snprintf(g_play_name, sizeof g_play_name, "%s", name);
    g_play_pos = pos1; g_play_build = build_idx;
    return g_play_rc;
}
static void env_reserve_slot(void){ g_reserve_slot++; }
static void env_clear_playreq(void){ g_clear_playreq++; }
static int env_playreq_pending(void){ return g_playreq_pending; }
static int env_queue_jump(int ord1){ g_queue_jump++; return ord1; }
static int env_love_path(int love_id, char *out, int cap){ (void)love_id; (void)cap; out[0] = 0; return g_love_path_rc; }
static int env_song_id_by_path(const char *path){ (void)path; return g_song_id; }
static int env_play_pos(int id, int list_type, const char *name){ (void)id; (void)list_type; (void)name; return g_play_pos_rc; }
static int env_reserved_set_book(const char *path){ (void)path; return g_reserved_set_book; }
static int env_reserved_set_playlist(long pid){ (void)pid; return g_reserved_set_playlist; }
static int env_reserved_player_pos(long pid, int row){ (void)pid; (void)row; return g_reserved_player_pos; }
static int env_plan_materialize(mdb_plan_t *plan){ (void)plan; return g_plan_materialize; }
static int env_plan_pos(const mdb_plan_t *plan, int song_id){ (void)plan; (void)song_id; return g_plan_pos; }
static void env_plan_free(mdb_plan_t *plan){ (void)plan; g_plan_free++; }
static int env_artist_mode(void){ return g_artist_mode; }
static int env_artist_plan(const char *key, mdb_plan_t *plan){ (void)key; (void)plan; return g_artist_plan; }
static int env_drill_context(int *list_type, char *name, int cap){ (void)name; (void)cap; *list_type = 1; return g_drill_context; }

static const struct playctl_env k_env = {
    .admit = env_admit, .toast = env_toast,
    .cancel_book_resume = env_cancel_book_resume, .disarm_book_eoc = env_disarm_book_eoc,
    .book_hold_off_adopt = env_book_hold_off_adopt, .book_begin = env_book_begin,
    .work_mode = env_work_mode, .set_play_mode = env_set_play_mode,
    .migrate_books = env_migrate_books,
    .play_list = env_play_list, .reserve_slot = env_reserve_slot,
    .clear_playreq = env_clear_playreq, .playreq_pending = env_playreq_pending,
    .queue_jump = env_queue_jump,
    .love_path = env_love_path, .song_id_by_path = env_song_id_by_path,
    .play_pos = env_play_pos, .reserved_set_book = env_reserved_set_book,
    .reserved_set_playlist = env_reserved_set_playlist,
    .reserved_player_pos = env_reserved_player_pos,
    .plan_materialize = env_plan_materialize, .plan_pos = env_plan_pos, .plan_free = env_plan_free,
    .artist_mode = env_artist_mode, .artist_plan = env_artist_plan,
    .drill_context = env_drill_context,
};

static void test_admission_rejected(void){
    reset();
    g_admit_why = "Output is busy";
    assert(ui_play_list(1, "", 1) == 0);
    assert(g_toasts == 1);
    assert(g_play_calls == 0);
    assert(g_reserve_slot == 0);
    assert(g_set_mode_calls == 0);
    assert(g_cancel_book_resume == 0);
    assert(ui_play_book("book.m4b", 0) == 0);
    assert(g_reserved_set_book == 1);
    assert(g_set_mode_calls == 0);
    assert(g_reserve_slot == 0);
    assert(g_book_begin == 0);
}

static void test_list_play_arms_playreq(void){
    reset();
    assert(ui_play_list(3, "Rock", 4) == 1);
    assert(g_play_calls == 1);
    assert(g_play_type == 3);
    assert(!strcmp(g_play_name, "Rock"));
    assert(g_play_pos == 4);
    assert(g_play_build == -1);
    assert(g_set_mode_calls == 0);
    assert(g_reserve_slot == 0);
    assert(g_cancel_book_resume == 1);
    assert(g_disarm_book_eoc == 1);
    assert(g_book_hold_off_adopt == 1);
}

static void test_book_failure_rolls_back(void){
    reset();
    g_play_rc = 0;
    assert(ui_play_book("book.m4b", 0) == 0);
    assert(g_set_mode_calls == 2);
    assert(g_set_mode_last == 2);
    assert(g_clear_playreq == 0);
    assert(g_book_begin == 0);
    g_set_mode_calls = 0;
    g_set_mode_last = -1;
    g_play_rc = 1;
    assert(ui_play_list(1, "", 1) == 1);
    assert(g_set_mode_calls == 0);
}

static void test_book_success_starts_session(void){
    reset();
    assert(ui_play_book("book.m4b", 1234) == 1);
    assert(g_set_mode_calls == 1);
    assert(g_set_mode_last == 4);
    assert(g_play_calls == 1);
    assert(g_play_type == 5);
    assert(g_play_pos == 1);
    assert(g_clear_playreq == 1);
    assert(g_book_begin == 1);
    assert(!strcmp(g_book_path, "book.m4b"));
    assert(g_book_resume == 1234);
    g_set_mode_calls = 0;
    g_set_mode_last = -1;
    assert(ui_play_list(1, "", 1) == 1);
    assert(g_set_mode_calls == 1);
    assert(g_set_mode_last == 2);
}

static void test_reserved_reset_once(void){
    reset();
    g_reserved_set_playlist = 2;
    g_reserved_player_pos = 3;
    assert(ui_play_playlist(9, 2) == 1);
    assert(g_set_mode_calls == 1);
    assert(g_set_mode_last == 2);
    assert(g_reserve_slot == 1);
    assert(g_play_calls == 1);
    assert(g_play_type == 5);
    assert(g_play_pos == 3);

    reset();
    int ids[1] = { 7 };
    mdb_plan_t plan;
    memset(&plan, 0, sizeof plan);
    plan.list_type = 5;
    plan.ids = ids;
    plan.count = 1;
    g_plan_pos = 2;
    assert(ui_play_plan(&plan, 7) == 1);
    assert(g_set_mode_calls == 1);
    assert(g_set_mode_last == 2);
    assert(g_reserve_slot == 1);
    assert(g_play_calls == 1);
    assert(g_play_type == 5);
    assert(g_play_pos == 2);
}

int main(void){
    playctl_set_env(&k_env);
    test_admission_rejected();
    test_list_play_arms_playreq();
    test_book_failure_rolls_back();
    test_book_success_starts_session();
    test_reserved_reset_once();
    printf("playctl_test PASS\n");
    return 0;
}
