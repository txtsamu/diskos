/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#ifndef DISKOS_PLAYCTL_H
#define DISKOS_PLAYCTL_H

#include "musicdb.h"

struct playctl_env {
    const char *(*admit)(void);
    void        (*toast)(const char *msg);
    void        (*cancel_book_resume)(void);
    void        (*disarm_book_eoc)(void);
    void        (*book_hold_off_adopt)(void);
    void        (*book_begin)(const char *path, long resume_ms);
    int         (*work_mode)(void);
    int         (*set_play_mode)(int mode);
    int         (*migrate_books)(void);
    int         (*play_list)(int list_type, const char *name, int pos1, int build_idx);
    void        (*reserve_slot)(void);
    void        (*clear_playreq)(void);
    int         (*playreq_pending)(void);
    int         (*queue_jump)(int ord1);
    int         (*love_path)(int love_id, char *out, int cap);
    int         (*song_id_by_path)(const char *path);
    int         (*play_pos)(int id, int list_type, const char *name);
    int         (*reserved_set_book)(const char *path);
    int         (*reserved_set_playlist)(long pid);
    int         (*reserved_player_pos)(long pid, int row);
    int         (*plan_materialize)(mdb_plan_t *plan);
    int         (*plan_pos)(const mdb_plan_t *plan, int song_id);
    void        (*plan_free)(mdb_plan_t *plan);
    int         (*artist_mode)(void);
    int         (*artist_plan)(const char *key, mdb_plan_t *plan);
    int         (*drill_context)(int *list_type, char *name, int cap);
};

void playctl_set_env(const struct playctl_env *env);

int  playctl_ensure_books_migrated(void);
void playctl_book_adopted(void);
int  playctl_song_click(int id);
int  playctl_search_click(int id);

int  ui_play_list(int list_type, const char *name, int pos1);
int  ui_play_favorite(int love_id, int pos1);
int  ui_play_playlist(long pid, int pos);
int  ui_queue_jump(int ord1);
int  ui_play_plan(mdb_plan_t *plan, int song_id);
int  ui_play_song_by_path(const char *path);
int  ui_play_book(const char *path, long resume_ms);

#endif
