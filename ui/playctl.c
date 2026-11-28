/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#include "playctl.h"
#include "booksess.h"
#include <string.h>

#define PLAYCTL_RESERVED_LIST  5
#define PLAYCTL_BOOK_PLAY_MODE 4

static const struct playctl_env *g_env;
static int g_book_single_mode;
static int g_books_migrated;

void playctl_set_env(const struct playctl_env *env){ g_env = env; }

int playctl_ensure_books_migrated(void){
    if(g_books_migrated) return 1;
    if(g_env->migrate_books()){ g_books_migrated = 1; return 1; }
    return 0;
}

static void leave_book_single(void){
    g_book_single_mode = 0;
    g_env->set_play_mode(g_env->work_mode());
}

void playctl_book_adopted(void){
    g_book_single_mode = 1;
    g_env->set_play_mode(PLAYCTL_BOOK_PLAY_MODE);
}

static void prepare_reserved(void){
    leave_book_single();
    g_env->reserve_slot();
}

static int play_list_ex(int list_type, const char *name, int pos1, int build_idx){
    const char *why = g_env->admit();
    if(why){ g_env->toast(why); return 0; }
    if(list_type != PLAYCTL_RESERVED_LIST && !playctl_ensure_books_migrated()){
        g_env->toast("Library is finishing setup - try again");
        return 0;
    }
    g_env->cancel_book_resume();
    g_env->disarm_book_eoc();
    g_env->book_hold_off_adopt();
    if(list_type != PLAYCTL_RESERVED_LIST && g_book_single_mode) leave_book_single();
    int sent = g_env->play_list(list_type, name, pos1, build_idx);
    if(sent < 0){ g_env->toast("Couldn't play that list"); return 0; }
    g_env->toast(sent ? "Starting..." : "Couldn't start playback");
    return sent;
}

int ui_play_list(int list_type, const char *name, int pos1){ return play_list_ex(list_type, name, pos1, -1); }

int ui_play_favorite(int love_id, int pos1){
    if(love_id <= 0 || pos1 < 1){ g_env->toast("Couldn't find that song"); return 0; }
    char lpath[256];
    if(!g_env->love_path(love_id, lpath, sizeof lpath)){ g_env->toast("Couldn't find that song"); return 0; }
    return play_list_ex(6, "", pos1, love_id);
}

int ui_play_playlist(long pid, int pos){
    int n = g_env->reserved_set_playlist(pid);
    if(n <= 0){ g_env->toast("Playlist is empty"); return 0; }
    prepare_reserved();
    if(pos < 1) pos = 1;
    int ppos = g_env->reserved_player_pos(pid, pos);
    if(ppos < 1){ g_env->toast("Couldn't find that song"); return 0; }
    return ui_play_list(PLAYCTL_RESERVED_LIST, "", ppos);
}

int ui_queue_jump(int ord1){
    const char *why = g_env->admit();
    if(why){ g_env->toast(why); return -1; }
    if(g_env->playreq_pending()){ g_env->toast("Queue is updating - try again"); return -1; }
    if(ord1 < 1 || ord1 > 0xFFFF) return -1;
    g_env->cancel_book_resume();
    g_env->disarm_book_eoc();
    return g_env->queue_jump(ord1);
}

int ui_play_plan(mdb_plan_t *plan, int song_id){
    if(!plan || !plan->ids || plan->count <= 0){ g_env->toast("Couldn't play that list"); return 0; }
    if(plan->list_type == PLAYCTL_RESERVED_LIST){
        if(!g_env->plan_materialize(plan)){ g_env->toast("Couldn't play that list"); return 0; }
        int pos = g_env->plan_pos(plan, song_id);
        if(pos < 1){ g_env->toast("Couldn't find that song"); return 0; }
        prepare_reserved();
        return play_list_ex(PLAYCTL_RESERVED_LIST, "", pos, -1);
    }
    if(plan->list_type != 2 && plan->list_type != 3 && plan->list_type != 7){ g_env->toast("Couldn't play that list"); return 0; }
    int pos = g_env->plan_pos(plan, song_id);
    if(pos < 1){ g_env->toast("Couldn't find that song"); return 0; }
    return play_list_ex(plan->list_type, plan->name, pos, -1);
}

int playctl_song_click(int id){
    int lt = 0; char name[256] = "";
    if(!g_env->drill_context(&lt, name, sizeof name)){
        lt = 1; name[0] = 0;
    }
    if(lt == 2 && g_env->artist_mode()){
        mdb_plan_t plan; int ok = 0;
        if(g_env->artist_plan(name, &plan)){ ok = ui_play_plan(&plan, id); g_env->plan_free(&plan); }
        else g_env->toast("Couldn't play that song");
        return ok;
    }
    int pos = g_env->play_pos(id, lt, name);
    if(pos < 1 && lt != 1){
        lt = 1; name[0] = 0;
        pos = g_env->play_pos(id, 1, "");
    }
    if(pos < 1){ g_env->toast("Couldn't find that song"); return 0; }
    return ui_play_list(lt, name, pos);
}

int playctl_search_click(int id){
    int pos = g_env->play_pos(id, 1, "");
    if(pos < 1){ g_env->toast("Couldn't find that song"); return 0; }
    return ui_play_list(1, "", pos);
}

int ui_play_song_by_path(const char *path){
    if(!path || !*path) return 0;
    int id = g_env->song_id_by_path(path);
    if(id <= 0){ g_env->toast("Not in library"); return 0; }
    int pos = g_env->play_pos(id, 1, "");
    if(pos < 1){ g_env->toast("Couldn't find that song"); return 0; }
    return ui_play_list(1, "", pos);
}

int ui_play_book(const char *path, long resume_ms){
    const char *why = g_env->admit();
    if(why){ g_env->toast(why); return 0; }
    if(!path || !*path) return 0;
    if(strlen(path) >= BOOKSESS_PATH_MAX - 4){ g_env->toast("Path too long"); return 0; }
    if(!g_env->reserved_set_book(path)){ g_env->toast("Couldn't start book"); return 0; }
    g_env->reserve_slot();
    int prev_single = g_book_single_mode;
    int prev_mode = prev_single ? PLAYCTL_BOOK_PLAY_MODE : g_env->work_mode();
    if(g_env->set_play_mode(PLAYCTL_BOOK_PLAY_MODE) != 0){ g_env->toast("Couldn't start book"); return 0; }
    g_book_single_mode = 1;
    if(!play_list_ex(PLAYCTL_RESERVED_LIST, "", 1, -1)){
        g_env->set_play_mode(prev_mode);
        g_book_single_mode = prev_single;
        return 0;
    }
    g_env->clear_playreq();
    g_env->book_begin(path, resume_ms);
    return 1;
}
