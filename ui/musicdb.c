/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#include "musicdb.h"
#include "mdb_core.h"
#include "playlistdb.h"
#include "sqlite3.h"
#include "sysconfig.h"
#define JSMN_HEADER
#include "jsmn.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <strings.h>
#include <time.h>

static mdb_song_t *g_songs = NULL;
static int g_n = 0;
static int g_cap = 0;
static int g_load_err = 0;

static char (*g_cart)[MDB_STR];                      static int  g_cart_n = -1;
static char (*g_calb)[MDB_STR], (*g_calb_ar)[MDB_STR]; static int *g_calb_ct; static int g_calb_n = -1;
static int *g_calb_rep;
static char (*g_cgen)[MDB_STR];                      static int *g_cgen_ct;  static int g_cgen_n = -1;
static int g_artist_mode;
static void groups_free(void){
    free(g_cart);    g_cart=NULL;    g_cart_n=-1;
    free(g_calb);    free(g_calb_ar); free(g_calb_ct); free(g_calb_rep);
    g_calb=NULL; g_calb_ar=NULL; g_calb_ct=NULL; g_calb_rep=NULL; g_calb_n=-1;
    free(g_cgen);    free(g_cgen_ct); g_cgen=NULL; g_cgen_ct=NULL; g_cgen_n=-1;
}

static int mdb_ensure_cap(int need){
    if(need <= g_cap) return 1;
    if((size_t)need + 16 > ((size_t)-1) / sizeof *g_songs) return 0;
    int nc = need + 16;
    mdb_song_t *p = realloc(g_songs, (size_t)nc * sizeof *g_songs);
    if(!p) return 0;
    g_songs = p; g_cap = nc; return 1;
}

static void trim(char *s){
    char *p = s; while(*p==' '||*p=='\t') p++;
    if(p!=s) memmove(s, p, strlen(p)+1);
    int n = (int)strlen(s);
    while(n>0 && (s[n-1]==' '||s[n-1]=='\t'||s[n-1]=='\r'||s[n-1]=='\n')) s[--n]=0;
}

static unsigned g_ui_read_depth;
static int g_ui_read_owns;
int mdb_ui_read_begin(void){
    sqlite3 *d=mdb_core_db();
    if(!d) return 0;
    int owns=sqlite3_get_autocommit(d);
    if(owns && !g_ui_read_depth && !mdb_playlist_sync_registry()) return 0;
    if(sqlite3_exec(d,"SAVEPOINT ui_read;",0,0,0)!=SQLITE_OK) return 0;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(d,"SELECT ID FROM SONG LIMIT 1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    sqlite3_finalize(st);
    if(rc==SQLITE_ROW || rc==SQLITE_DONE){
        if(!g_ui_read_depth) g_ui_read_owns=owns;
        g_ui_read_depth++; return 1;
    }
    sqlite3_exec(d,"ROLLBACK TO ui_read; RELEASE ui_read;",0,0,0);
    if(owns && !sqlite3_get_autocommit(d)) sqlite3_exec(d,"ROLLBACK;",0,0,0);
    return 0;
}
void mdb_ui_read_end(void){
    sqlite3 *d = mdb_core_db_raw();
    if(!d || !g_ui_read_depth) return;
    g_ui_read_depth--;
    if(sqlite3_exec(d,"RELEASE ui_read;",0,0,0)!=SQLITE_OK){
        if(!g_ui_read_depth && g_ui_read_owns) sqlite3_exec(d,"ROLLBACK;",0,0,0);
        else sqlite3_exec(d,"ROLLBACK TO ui_read; RELEASE ui_read;",0,0,0);
    }
    if(!g_ui_read_depth) g_ui_read_owns=0;
}
int mdb_song_accent(const char *path){
    sqlite3 *d = mdb_core_db_ro(); if(!d || !path) return 0;
    sqlite3_stmt *st; int rgb = 0;
    if(sqlite3_prepare_v2(d, "SELECT ACCENT FROM SONG WHERE PATH=? LIMIT 1;", -1, &st, NULL) == SQLITE_OK){
        sqlite3_bind_text(st, 1, path, -1, SQLITE_STATIC);
        if(sqlite3_step(st) == SQLITE_ROW) rgb = sqlite3_column_int(st, 0);
        sqlite3_finalize(st);
    }
    return rgb;
}
int mdb_set_song_accent(const char *path, int rgb, const char *cover_key){
    sqlite3 *d = mdb_core_db_w(); if(!d || !path) return 0;
    mdb_core_db_w_lock();
    sqlite3_stmt *st;
    if(sqlite3_prepare_v2(d, "UPDATE SONG SET ACCENT=?, ACCENT_KEY=? WHERE PATH=?;", -1, &st, NULL) != SQLITE_OK){
        mdb_core_db_w_unlock();
        return 0;
    }
    sqlite3_bind_int(st, 1, rgb);
    if(cover_key && cover_key[0]) sqlite3_bind_text(st, 2, cover_key, -1, SQLITE_STATIC); else sqlite3_bind_null(st, 2);
    sqlite3_bind_text(st, 3, path, -1, SQLITE_STATIC);
    int rc = sqlite3_step(st);
    int changed = sqlite3_changes(d);
    sqlite3_finalize(st);
    mdb_core_db_w_unlock();
    return rc == SQLITE_DONE && changed > 0;
}
int mdb_song_accent_fresh(const char *path, const char *cover_key){
    sqlite3 *d = mdb_core_db_w(); if(!d || !path || !cover_key || !cover_key[0]) return 0;
    mdb_core_db_w_lock();
    sqlite3_stmt *st; int rgb = 0, fresh = 0, legacy = 0;
    if(sqlite3_prepare_v2(d, "SELECT ACCENT, ACCENT_KEY FROM SONG WHERE PATH=? LIMIT 1;", -1, &st, NULL) == SQLITE_OK){
        sqlite3_bind_text(st, 1, path, -1, SQLITE_STATIC);
        if(sqlite3_step(st) == SQLITE_ROW){
            rgb = sqlite3_column_int(st, 0);
            const unsigned char *k = sqlite3_column_text(st, 1);
            if(rgb && !k) legacy = 1;
            else if(rgb && !strcmp((const char *)k, cover_key)) fresh = 1;
        }
        sqlite3_finalize(st);
    }
    if(legacy && sqlite3_prepare_v2(d, "UPDATE SONG SET ACCENT_KEY=? WHERE PATH=? AND ACCENT_KEY IS NULL;", -1, &st, NULL) == SQLITE_OK){
        sqlite3_bind_text(st, 1, cover_key, -1, SQLITE_STATIC); sqlite3_bind_text(st, 2, path, -1, SQLITE_STATIC);
        fresh = (sqlite3_step(st) == SQLITE_DONE);
        sqlite3_finalize(st);
    }
    mdb_core_db_w_unlock();
    return fresh;
}
void mdb_checkpoint(void){
    sqlite3 *d = mdb_core_db(); if(!d) return;
    sqlite3_stmt *st = NULL;
    if(sqlite3_prepare_v2(d, "PRAGMA wal_checkpoint(TRUNCATE);", -1, &st, NULL) != SQLITE_OK){
        fprintf(stderr, "mdb_checkpoint: TRUNCATE checkpoint could not start\n");
        return;
    }
    int rc = sqlite3_step(st);
    int busy = rc == SQLITE_ROW ? sqlite3_column_int(st, 0) : -1;
    sqlite3_finalize(st);
    if(rc != SQLITE_ROW || busy != 0)
        fprintf(stderr, "mdb_checkpoint: TRUNCATE checkpoint incomplete (rc=%d busy=%d)\n", rc, busy);
}
int mdb_prewarm_next(int after_id, int *id, char *path, int cap){
    sqlite3 *d = mdb_core_db_ro(); if(!d) return 0;
    sqlite3_stmt *st; int found = 0;
    if(sqlite3_prepare_v2(d, "SELECT ID, PATH FROM SONG WHERE ID > ? ORDER BY ID LIMIT 1;", -1, &st, NULL) == SQLITE_OK){
        sqlite3_bind_int(st, 1, after_id);
        if(sqlite3_step(st) == SQLITE_ROW){
            if(id) *id = sqlite3_column_int(st, 0);
            const char *p = (const char*)sqlite3_column_text(st, 1);
            if(path && cap>0) snprintf(path, cap, "%s", p ? p : "");
            found = 1;
        }
        sqlite3_finalize(st);
    }
    return found;
}
static unsigned album_hash(const char *v){ unsigned h = 2166136261u; for(const unsigned char *q = (const unsigned char *)v; *q; q++) h = (h ^ *q) * 16777619u; return h; }
static const char *colt(sqlite3_stmt *st, int i){
    const char *t = (const char*)sqlite3_column_text(st, i);
    return t ? t : "";
}
static int playlist_has_m3u_cols(sqlite3 *d){ return mdb_core_table_has_col(d, "CUSTOM_PLAYLIST", "IS_M3U") && mdb_core_table_has_col(d, "CUSTOM_PLAYLIST", "M3U_PATH"); }

#define MDB_SONG_ORDER \
    "CASE WHEN IS_CUE=0 AND IS_ISO=0 THEN 1 WHEN IS_CUE=1 OR IS_ISO=1 THEN 2 END," \
    "CASE WHEN (IS_CUE=0 AND IS_ISO=0) THEN CASE WHEN TITLE IS NOT NULL THEN TITLE_CODE ELSE NAME_CODE END END," \
    "CASE WHEN (IS_CUE=1 OR IS_ISO=1) THEN NAME_CODE END,CASE WHEN (IS_CUE=1 OR IS_ISO=1) THEN ID END," \
    "CASE WHEN (IS_CUE=1 OR IS_ISO=1) THEN TRACK END,ID"
#define MDB_GROUP_CODE_EXPR "CASE WHEN NULLIF(ALBUM_ARTIST,'') IS NOT NULL AND ALBUM_ARTIST_CODE IS NOT NULL THEN ALBUM_ARTIST_CODE ELSE ARTIST_CODE END"
#define MDB_BOOK_SUFFIX "lower(substr(PATH,-4))='.m4b'"

int mdb_load(void){
    g_n = 0; g_load_err = 0;
    groups_free();
    sqlite3 *d = mdb_core_db(); if(!d){ g_load_err = 1; return 0; }
    if(sqlite3_get_autocommit(d)) mdb_core_ensure_indexes(d);
    sqlite3_stmt *cst;
    int count = 0, count_ok = 0;
    if(sqlite3_prepare_v2(d, "SELECT COUNT(*) FROM SONG;", -1, &cst, NULL) == SQLITE_OK){
        if(sqlite3_step(cst) == SQLITE_ROW){ count = sqlite3_column_int(cst, 0); count_ok = 1; }
        sqlite3_finalize(cst);
    }
    if(!count_ok){ g_load_err = 1; return 0; }
    if(count > 0 && !mdb_ensure_cap(count)) g_load_err = 1;
    if(g_cap == 0){ if(count > 0) g_load_err = 1; return 0; }
    sqlite3_stmt *st;
    int has_aa = mdb_core_table_has_col(d, "SONG", "ALBUM_ARTIST");
    int has_codes = mdb_core_table_has_col(d, "SONG", "TITLE_CODE") && mdb_core_table_has_col(d, "SONG", "NAME_CODE")
                 && mdb_core_table_has_col(d, "SONG", "ARTIST_CODE") && mdb_core_table_has_col(d, "SONG", "ALBUM_CODE")
                 && mdb_core_table_has_col(d, "SONG", "GENRE_CODE") && mdb_core_table_has_col(d, "SONG", "IS_CUE") && mdb_core_table_has_col(d, "SONG", "IS_ISO");
    char codes[400], sql[1400];
    if(has_codes)
        snprintf(codes, sizeof codes, "IFNULL(ARTIST_CODE,0),IFNULL(ALBUM_CODE,0),IFNULL(GENRE_CODE,0),IFNULL(%s,0)",
                 has_aa && mdb_core_table_has_col(d, "SONG", "ALBUM_ARTIST_CODE") ? MDB_GROUP_CODE_EXPR : "ARTIST_CODE");
    else snprintf(codes, sizeof codes, "0,0,0,0");
    snprintf(sql, sizeof sql,
        "SELECT IFNULL(TITLE,IFNULL(NAME,'Untitled')),IFNULL(ARTIST,''),IFNULL(ALBUM,''),"
        "IFNULL(DURATION,0),ID,IFNULL(GENRE,''),%s,IFNULL(TRACK,0),%s FROM SONG "
        "WHERE PATH NOT LIKE '%%.m4b' "
        "ORDER BY %s;",
        has_aa ? "IFNULL(COALESCE(NULLIF(ALBUM_ARTIST,''),ARTIST),'')" : "IFNULL(ARTIST,'')",
        codes,
        has_codes ? MDB_SONG_ORDER : "1 COLLATE NOCASE");
    if(sqlite3_prepare_v2(d, sql, -1, &st, NULL) != SQLITE_OK){ g_load_err = 1; return 0; }
    int rc = SQLITE_DONE;
    while(g_n < g_cap && (rc = sqlite3_step(st)) == SQLITE_ROW){
        mdb_song_t *s = &g_songs[g_n++];
        snprintf(s->title,  MDB_STR, "%s", colt(st,0));
        snprintf(s->artist, MDB_STR, "%s", colt(st,1));
        snprintf(s->album,  MDB_STR, "%s", colt(st,2));
        s->album_h = album_hash(colt(st,2));
        s->dur_ms = sqlite3_column_int(st,3);
        s->id     = sqlite3_column_int(st,4);
        snprintf(s->genre,  MDB_STR, "%s", colt(st,5));
        snprintf(s->artist_group, MDB_STR, "%s", colt(st,6));
        s->track  = sqlite3_column_int(st,7);
        s->code_artist = sqlite3_column_int(st,8); s->code_album = sqlite3_column_int(st,9);
        s->code_genre  = sqlite3_column_int(st,10); s->code_group = sqlite3_column_int(st,11);
        trim(s->title); trim(s->artist); trim(s->album); trim(s->genre);
    }
    if(rc != SQLITE_ROW && rc != SQLITE_DONE) g_load_err = 1;
    sqlite3_finalize(st);
    return g_n;
}

int mdb_song_count(void){ return g_n; }
int mdb_total_song_count(void){
    sqlite3 *d = mdb_core_db(); if(!d) return -1;
    sqlite3_stmt *st; int total = -1;
    if(sqlite3_prepare_v2(d, "SELECT COUNT(*) FROM SONG;", -1, &st, NULL) == SQLITE_OK){
        if(sqlite3_step(st) == SQLITE_ROW) total = sqlite3_column_int(st, 0);
        sqlite3_finalize(st);
    }
    if(total >= 0 && sqlite3_prepare_v2(d, "SELECT COUNT(*) FROM BOOKS;", -1, &st, NULL) == SQLITE_OK){
        if(sqlite3_step(st) == SQLITE_ROW) total += sqlite3_column_int(st, 0);
        sqlite3_finalize(st);
    }
    return total;
}
int mdb_load_failed(void){ return g_load_err; }
const mdb_song_t *mdb_song(int i){ return (i>=0 && i<g_n) ? &g_songs[i] : NULL; }

int mdb_song_path(int id, char *out, int cap){
    if(!out || cap<=0) return 0;
    out[0]=0;
    sqlite3 *d = mdb_core_db(); if(!d) return 0;
    sqlite3_stmt *st;
    if(sqlite3_prepare_v2(d, "SELECT PATH FROM SONG WHERE ID=? LIMIT 1;", -1, &st, NULL) != SQLITE_OK) return 0;
    sqlite3_bind_int(st, 1, id);
    if(sqlite3_step(st) == SQLITE_ROW) snprintf(out, cap, "%s", colt(st,0));
    sqlite3_finalize(st);
    return out[0] ? 1 : 0;
}

#define MDB_IN_CHUNK 400
static int in_query(char *sql, int cap, const char *head, int n, const char *tail){
    int w = snprintf(sql, (size_t)cap, "%s", head);
    for(int i = 0; i < n && w > 0 && w < cap; i++)
        w += snprintf(sql + w, (size_t)(cap - w), "%s?", i ? "," : "");
    if(w > 0 && w < cap) w += snprintf(sql + w, (size_t)(cap - w), "%s", tail);
    return w > 0 && w < cap;
}
int mdb_song_paths(const int *ids, int n, char *out, int stride, int cap){
    if(!ids || !out || n <= 0 || cap <= 0 || stride < cap) return 0;
    for(int i = 0; i < n; i++) out[(size_t)i * (size_t)stride] = 0;
    sqlite3 *d = mdb_core_db(); if(!d) return 0;
    int filled = 0;
    for(int base = 0; base < n; base += MDB_IN_CHUNK){
        int cnt = n - base; if(cnt > MDB_IN_CHUNK) cnt = MDB_IN_CHUNK;
        char sql[1024];
        if(!in_query(sql, sizeof sql, "SELECT ID,PATH FROM SONG WHERE ID IN (", cnt, ");")) return 0;
        sqlite3_stmt *st = NULL;
        if(sqlite3_prepare_v2(d, sql, -1, &st, NULL) != SQLITE_OK) return 0;
        for(int i = 0; i < cnt; i++){
            if(sqlite3_bind_int(st, i + 1, ids[base + i]) != SQLITE_OK){ sqlite3_finalize(st); return 0; }
        }
        int rc;
        while((rc = sqlite3_step(st)) == SQLITE_ROW){
            int id = sqlite3_column_int(st, 0);
            const char *p = (const char *)sqlite3_column_text(st, 1);
            for(int i = 0; i < cnt; i++){
                if(ids[base + i] != id) continue;
                snprintf(out + (size_t)(base + i) * (size_t)stride, (size_t)cap, "%s", p ? p : "");
                filled++;
            }
        }
        sqlite3_finalize(st);
        if(rc != SQLITE_DONE) return 0;
    }
    return filled;
}

int mdb_song_id_by_path(const char *path){
    if(!path || !*path) return 0;
    sqlite3 *d = mdb_core_db(); if(!d) return 0;
    sqlite3_stmt *st;
    if(sqlite3_prepare_v2(d, "SELECT ID FROM SONG WHERE PATH=? LIMIT 1;", -1, &st, NULL) != SQLITE_OK) return 0;
    sqlite3_bind_text(st, 1, path, -1, SQLITE_TRANSIENT);
    int id = (sqlite3_step(st) == SQLITE_ROW) ? sqlite3_column_int(st, 0) : 0;
    sqlite3_finalize(st);
    return id;
}

int mdb_song_album(int id, char *out, int cap){
    if(!out || cap<=0) return 0;
    out[0]=0;
    sqlite3 *d = mdb_core_db(); if(!d) return 0;
    sqlite3_stmt *st;
    if(sqlite3_prepare_v2(d, "SELECT IFNULL(ALBUM,'') FROM SONG WHERE ID=? LIMIT 1;", -1, &st, NULL) != SQLITE_OK) return 0;
    sqlite3_bind_int(st, 1, id);
    if(sqlite3_step(st) == SQLITE_ROW) snprintf(out, cap, "%s", colt(st,0));
    sqlite3_finalize(st);
    return out[0] ? 1 : 0;
}

int mdb_song_meta_by_path(const char *path, char *album, int acap, char *artist, int arcap){
    if(album && acap>0) album[0]=0;
    if(artist && arcap>0) artist[0]=0;
    if(!path || !path[0]) return 0;
    sqlite3 *d = mdb_core_db(); if(!d) return 0;
    sqlite3_stmt *st;
    if(sqlite3_prepare_v2(d, "SELECT IFNULL(ALBUM,''),IFNULL(ARTIST,'') FROM SONG WHERE PATH=? LIMIT 1;",
                          -1, &st, NULL) != SQLITE_OK) return 0;
    sqlite3_bind_text(st, 1, path, -1, SQLITE_STATIC);
    int found = 0;
    if(sqlite3_step(st) == SQLITE_ROW){
        if(album  && acap>0)  snprintf(album,  acap,  "%s", colt(st,0));
        if(artist && arcap>0) snprintf(artist, arcap, "%s", colt(st,1));
        found = 1;
    }
    sqlite3_finalize(st);
    return found;
}

int mdb_current_play(mdb_song_t *out, int *pos_ms, int *is_playing){
    if(out) memset(out, 0, sizeof *out);
    if(pos_ms) *pos_ms = 0;
    if(is_playing) *is_playing = 0;
    sqlite3 *d = mdb_core_db(); if(!d) return 0;
    int mid = 0, pos = 0, play = 0;
    sqlite3_stmt *st;
    if(sqlite3_prepare_v2(d, "SELECT MUSIC_ID,IFNULL(POSITION,0),IFNULL(IS_PLAYING,0) "
                             "FROM MEMORY_PLAY ORDER BY ID DESC LIMIT 1;", -1, &st, NULL) == SQLITE_OK){
        if(sqlite3_step(st) == SQLITE_ROW){
            mid  = sqlite3_column_int(st,0);
            pos  = sqlite3_column_int(st,1);
            play = sqlite3_column_int(st,2);
        }
        sqlite3_finalize(st);
    }
    if(mid <= 0) return 0;
    if(sqlite3_prepare_v2(d, "SELECT IFNULL(TITLE,IFNULL(NAME,'Untitled')),IFNULL(ARTIST,''),"
                             "IFNULL(ALBUM,''),IFNULL(DURATION,0),ID FROM SONG WHERE ID=? LIMIT 1;",
                             -1, &st, NULL) != SQLITE_OK) return 0;
    sqlite3_bind_int(st, 1, mid);
    int got = 0;
    if(sqlite3_step(st) == SQLITE_ROW){
        if(out){
            snprintf(out->title,  MDB_STR, "%s", colt(st,0));
            snprintf(out->artist, MDB_STR, "%s", colt(st,1));
            snprintf(out->album,  MDB_STR, "%s", colt(st,2));
            out->dur_ms = sqlite3_column_int(st,3);
            out->id     = sqlite3_column_int(st,4);
        }
        if(pos_ms) *pos_ms = pos;
        if(is_playing) *is_playing = play;
        got = 1;
    }
    sqlite3_finalize(st);
    return got;
}

int mdb_play_pos(int id, int list_type, const char *name){
    static const char *ORDER_TAIL =
        "CASE WHEN IS_CUE=0 AND IS_ISO=0 THEN 1 WHEN IS_CUE=1 OR IS_ISO=1 THEN 2 END,"
        "CASE WHEN (IS_CUE=0 AND IS_ISO=0) THEN CASE WHEN TITLE IS NOT NULL THEN TITLE_CODE ELSE NAME_CODE END END,"
        "CASE WHEN (IS_CUE=1 OR IS_ISO=1) THEN NAME_CODE END,"
        "CASE WHEN (IS_CUE=1 OR IS_ISO=1) THEN ID END,"
        "CASE WHEN (IS_CUE=1 OR IS_ISO=1) THEN TRACK END";
    static const char *ORDER_ALBUM =
        "CASE WHEN DISC=0 THEN 1 ELSE 0 END,DISC,"
        "CASE WHEN TRACK=0 THEN 1 ELSE 0 END,TRACK,"
        "CASE WHEN TITLE IS NOT NULL THEN TITLE_CODE ELSE NAME_CODE END";

    sqlite3 *d = mdb_core_db(); if(!d) return 0;
    const char *order = (list_type==3) ? ORDER_ALBUM : ORDER_TAIL;
    const char *col   = (list_type==3) ? "ALBUM" : (list_type==2) ? "ARTIST" : (list_type==10) ? "GENRE" : NULL;
    if(list_type == 2){
        int cls = sysconfig_get(SC_ARTIST_CLASS);
        if(cls < 0) return 0;
        if(cls == 1) col = "COALESCE(ALBUM_ARTIST,ARTIST)";
    }
    char sql[1400];
    if(col)
        snprintf(sql, sizeof sql,
            "SELECT pos FROM (SELECT ID,ROW_NUMBER() OVER (ORDER BY %s) pos FROM SONG WHERE %s=? AND PATH NOT LIKE '%%.m4b') WHERE ID=?;",
            order, col);
    else
        snprintf(sql, sizeof sql,
            "SELECT pos FROM (SELECT ID,ROW_NUMBER() OVER (ORDER BY %s) pos FROM SONG WHERE PATH NOT LIKE '%%.m4b') WHERE ID=?;", order);
    sqlite3_stmt *st;
    if(sqlite3_prepare_v2(d, sql, -1, &st, NULL) != SQLITE_OK) return 0;
    if(col){ sqlite3_bind_text(st,1,name?name:"",-1,SQLITE_STATIC); sqlite3_bind_int(st,2,id); }
    else   { sqlite3_bind_int(st,1,id); }
    int pos = 0;
    if(sqlite3_step(st) == SQLITE_ROW){ int v=sqlite3_column_int(st,0); if(v>=1) pos=v; }
    sqlite3_finalize(st);
    return pos;
}

#define MDB_ALBUM_ORDER "CASE WHEN DISC=0 THEN 1 ELSE 0 END,DISC,CASE WHEN TRACK=0 THEN 1 ELSE 0 END,TRACK," \
                        "CASE WHEN TITLE IS NOT NULL THEN TITLE_CODE ELSE NAME_CODE END"
#define MDB_TYPE7_MAX 1000
#define MDB_KEY_WHERE "((COALESCE(ALBUM_ARTIST,ARTIST)=?1) OR (?1 IS NULL AND COALESCE(ALBUM_ARTIST,ARTIST) IS NULL)) AND ALBUM=?2"
int mdb_album_keys(mdb_album_key_t *keys, int *counts, int *rep_ids, int cap){
    sqlite3 *d = mdb_core_db(); if(!d) return -1;
    sqlite3_stmt *st;
    static const char *SQL_CODE =
        "SELECT O, ALBUM, N, ID FROM (SELECT COALESCE(ALBUM_ARTIST,ARTIST) O, ALBUM, ID, COUNT(*) OVER w N, ALBUM_CODE C,"
        " ROW_NUMBER() OVER (w ORDER BY " MDB_ALBUM_ORDER ") RN FROM SONG"
        " WHERE ALBUM IS NOT NULL AND ALBUM<>'' AND PATH NOT LIKE '%.m4b'"
        " WINDOW w AS (PARTITION BY COALESCE(ALBUM_ARTIST,ARTIST), ALBUM)) WHERE RN=1"
        " ORDER BY IFNULL(C,0), ALBUM COLLATE NOCASE, ALBUM, O COLLATE NOCASE, O;";
    static const char *SQL_NAME =
        "SELECT O, ALBUM, N, ID FROM (SELECT COALESCE(ALBUM_ARTIST,ARTIST) O, ALBUM, ID, COUNT(*) OVER w N,"
        " ROW_NUMBER() OVER (w ORDER BY CASE WHEN DISC=0 THEN 1 ELSE 0 END,DISC,CASE WHEN TRACK=0 THEN 1 ELSE 0 END,TRACK,ID) RN FROM SONG"
        " WHERE ALBUM IS NOT NULL AND ALBUM<>'' AND PATH NOT LIKE '%.m4b'"
        " WINDOW w AS (PARTITION BY COALESCE(ALBUM_ARTIST,ARTIST), ALBUM)) WHERE RN=1"
        " ORDER BY ALBUM COLLATE NOCASE, ALBUM, O COLLATE NOCASE, O;";
    if(sqlite3_prepare_v2(d, SQL_CODE, -1, &st, NULL) != SQLITE_OK && sqlite3_prepare_v2(d, SQL_NAME, -1, &st, NULL) != SQLITE_OK) return -1;
    int n = 0, rc;
    while((rc = sqlite3_step(st)) == SQLITE_ROW){
        if(n < cap){
            const unsigned char *o = sqlite3_column_text(st, 0), *al = sqlite3_column_text(st, 1);
            if(!al || (o && strlen((const char *)o) >= MDB_STR) || strlen((const char *)al) >= MDB_STR){ continue; }
            keys[n].owner_null = (sqlite3_column_type(st, 0) == SQLITE_NULL);
            snprintf(keys[n].owner, MDB_STR, "%s", o ? (const char *)o : "");
            snprintf(keys[n].album, MDB_STR, "%s", (const char *)al);
            if(counts)  counts[n]  = sqlite3_column_int(st, 2);
            if(rep_ids) rep_ids[n] = sqlite3_column_int(st, 3);
        }
        n++;
    }
    sqlite3_finalize(st);
    if(rc != SQLITE_DONE) return -1;
    return n < cap ? n : cap;
}
static int ids_ordered(const char *where, const char *p1, int p1null, const char *p2, int no_books, int *ids, int cap){
    sqlite3 *d = mdb_core_db(); if(!d) return -1;
    char sql[700];
    snprintf(sql, sizeof sql, "SELECT ID FROM SONG WHERE %s%s ORDER BY " MDB_ALBUM_ORDER ";", where,
             no_books ? " AND PATH NOT LIKE '%.m4b'" : "");
    sqlite3_stmt *st;
    if(sqlite3_prepare_v2(d, sql, -1, &st, NULL) != SQLITE_OK) return -1;
    if(p1null) sqlite3_bind_null(st, 1); else sqlite3_bind_text(st, 1, p1 ? p1 : "", -1, SQLITE_STATIC);
    if(p2) sqlite3_bind_text(st, 2, p2, -1, SQLITE_STATIC);
    int n = 0, rc;
    while((rc = sqlite3_step(st)) == SQLITE_ROW){ if(n < cap) ids[n] = sqlite3_column_int(st, 0); n++; }
    sqlite3_finalize(st);
    return rc == SQLITE_DONE ? n : -1;
}
int mdb_album_key_song_ids(const mdb_album_key_t *k, int *ids, int cap){
    if(!k || !k->album[0]) return -1;
    return ids_ordered(MDB_KEY_WHERE, k->owner, k->owner_null, k->album, 1, ids, cap);
}
static int same_seq(const int *a, int na, const int *b, int nb){ return na == nb && (na == 0 || !memcmp(a, b, (size_t)na * sizeof *a)); }
int mdb_album_plan(const mdb_album_key_t *k, mdb_plan_t *plan){
    if(!k || !plan || !k->album[0]) return 0;
    memset(plan, 0, sizeof *plan);
    int n = mdb_album_key_song_ids(k, NULL, 0);
    if(n <= 0) return 0;
    int *a = malloc((size_t)n * sizeof *a), *b = malloc((size_t)(n + 1) * sizeof *b);
    if(!a || !b){ free(a); free(b); return 0; }
    if(mdb_album_key_song_ids(k, a, n) != n){ free(a); free(b); return 0; }
    int m = ids_ordered("ALBUM=?1", k->album, 0, NULL, 0, b, n + 1);
    if(same_seq(a, n, b, m)){
        plan->list_type = 3; snprintf(plan->name, sizeof plan->name, "%s", k->album);
    } else {
        int cls = sysconfig_get(SC_ARTIST_CLASS);
        int quotable = !k->owner_null && !strchr(k->owner, '"') && !strchr(k->album, '"')
                    && strlen(k->owner) < MDB_TYPE7_MAX && strlen(k->album) < MDB_TYPE7_MAX;
        m = -1;
        if(cls >= 0 && quotable)
            m = ids_ordered(cls == 1 ? "(ALBUM_ARTIST=?1 OR (ALBUM_ARTIST IS NULL AND ARTIST=?1)) AND ALBUM=?2" : "ARTIST=?1 AND ALBUM=?2",
                            k->owner, 0, k->album, 0, b, n + 1);
        if(m >= 0 && same_seq(a, n, b, m)){
            plan->list_type = 7;
            int w = snprintf(plan->name, sizeof plan->name, "{\"artist\":\"%s\", \"album\":\"%s\"}", k->owner, k->album);
            if(w < 0 || w >= (int)sizeof plan->name) plan->list_type = 5;
        } else plan->list_type = 5;
        if(plan->list_type == 5) plan->name[0] = 0;
    }
    free(b);
    plan->ids = a; plan->count = n;
    return 1;
}
int mdb_plan_materialize(mdb_plan_t *plan){
    if(!plan || plan->list_type != 5 || !plan->ids || plan->count <= 0) return 0;
    sqlite3 *d = mdb_core_db(); if(!d) return 0;
    if(sqlite3_exec(d, "BEGIN IMMEDIATE;", 0, 0, 0) != SQLITE_OK) return 0;
    int ok = sqlite3_exec(d, "INSERT OR IGNORE INTO CUSTOM_PLAYLIST_INDEX (LIST_ID,LIST_NAME,M3U_PATH) VALUES ("
                             XSTR(DISKOS_RSV_LISTID) ",'diskos-book','');", 0, 0, 0) == SQLITE_OK
          && sqlite3_exec(d, "DELETE FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=" XSTR(DISKOS_RSV_LISTID) ";", 0, 0, 0) == SQLITE_OK;
    sqlite3_stmt *ins = NULL;
    int m3u = ok && playlist_has_m3u_cols(d);
    if(ok && sqlite3_prepare_v2(d, m3u ?
        "INSERT INTO CUSTOM_PLAYLIST (PLAYLIST_ID,PATH,NAME,TITLE,ALBUM,ARTIST,GENRE,DISC,TRACK,IS_CUE,IS_ISO,IS_DSD,OFFSET,DURATION,"
        "ALBUM_ARTIST,IS_M3U,M3U_PATH) "
        "SELECT " XSTR(DISKOS_RSV_LISTID) ",PATH,NAME,TITLE,ALBUM,ARTIST,GENRE,DISC,TRACK,IS_CUE,IS_ISO,IS_DSD,OFFSET,"
        "(CASE WHEN DURATION>0 THEN DURATION ELSE 86400000 END),ALBUM_ARTIST,IFNULL(IS_M3U,0),IFNULL(M3U_PATH,'') "
        "FROM SONG WHERE ID=?1;" :
        "INSERT INTO CUSTOM_PLAYLIST (PLAYLIST_ID,PATH,NAME,TITLE,ALBUM,ARTIST,GENRE,DISC,TRACK,IS_CUE,IS_ISO,IS_DSD,OFFSET,DURATION,"
        "ALBUM_ARTIST) "
        "SELECT " XSTR(DISKOS_RSV_LISTID) ",PATH,NAME,TITLE,ALBUM,ARTIST,GENRE,DISC,TRACK,IS_CUE,IS_ISO,IS_DSD,OFFSET,"
        "(CASE WHEN DURATION>0 THEN DURATION ELSE 86400000 END),ALBUM_ARTIST "
        "FROM SONG WHERE ID=?1;", -1, &ins, NULL) != SQLITE_OK) ok = 0;
    for(int i = 0; ok && i < plan->count; i++){
        sqlite3_reset(ins); sqlite3_bind_int(ins, 1, plan->ids[i]);
        if(sqlite3_step(ins) != SQLITE_DONE || sqlite3_changes(d) != 1) ok = 0;
    }
    if(ins) sqlite3_finalize(ins);
    if(!ok || sqlite3_exec(d, "COMMIT;", 0, 0, 0) != SQLITE_OK){ sqlite3_exec(d, "ROLLBACK;", 0, 0, 0); return 0; }
    int *order = malloc((size_t)plan->count * sizeof *order);
    int *sorted = malloc((size_t)plan->count * sizeof *sorted);
    if(!order || !sorted){ free(order); free(sorted); return 0; }
    memcpy(sorted, plan->ids, (size_t)plan->count * sizeof *sorted);
    qsort(sorted, (size_t)plan->count, sizeof *sorted, mdb_id_cmp);
    sqlite3_stmt *rd;
    int n = 0; ok = 1;
    if(sqlite3_prepare_v2(d, "SELECT c.ID,s.ID FROM CUSTOM_PLAYLIST c JOIN SONG s "
                              "ON s.PATH=c.PATH AND s.TRACK IS c.TRACK AND s.IS_CUE IS c.IS_CUE AND s.IS_ISO IS c.IS_ISO "
                              "WHERE c.PLAYLIST_ID=" XSTR(DISKOS_RSV_LISTID) " ORDER BY c.ID;",
                          -1, &rd, NULL) != SQLITE_OK){ free(sorted); free(order); return 0; }
    sqlite3_int64 cur = 0; int have_cur = 0, id = 0, hits = 0, rrc;
    while(ok && (rrc = sqlite3_step(rd)) == SQLITE_ROW){
        sqlite3_int64 rowid = sqlite3_column_int64(rd, 0);
        if(have_cur && rowid != cur){
            if(hits != 1 || n >= plan->count) ok = 0;
            else order[n++] = id;
        }
        if(rowid != cur || !have_cur){ cur = rowid; have_cur = 1; id = 0; hits = 0; }
        int cand = sqlite3_column_int(rd, 1);
        if(bsearch(&cand, sorted, (size_t)plan->count, sizeof *sorted, mdb_id_cmp) != NULL){ id = cand; hits++; }
    }
    if(ok && have_cur){
        if(hits != 1 || n >= plan->count) ok = 0;
        else order[n++] = id;
    }
    if(ok && rrc != SQLITE_DONE) ok = 0;
    sqlite3_finalize(rd);
    if(!ok || n != plan->count){ free(sorted); free(order); return 0; }
    int dup = 0;
    memcpy(sorted, order, (size_t)n * sizeof *sorted);
    qsort(sorted, (size_t)n, sizeof *sorted, mdb_id_cmp);
    for(int i = 1; i < n && !dup; i++) dup = (sorted[i-1] == sorted[i]);
    free(sorted);
    if(dup){ free(order); return 0; }
    free(plan->ids); plan->ids = order;
    return 1;
}
int mdb_plan_pos(const mdb_plan_t *plan, int song_id){
    if(!plan || !plan->ids) return 0;
    for(int i = 0; i < plan->count; i++) if(plan->ids[i] == song_id) return i + 1;
    return 0;
}
void mdb_plan_free(mdb_plan_t *plan){ if(plan){ free(plan->ids); plan->ids = NULL; plan->count = 0; } }

int mdb_subtrack_count(const char *path, int iso_only){
    sqlite3 *d = mdb_core_db_ro(); if(!d || !path) return 0;
    sqlite3_stmt *st; int n = 0;
    if(sqlite3_prepare_v2(d, iso_only ? "SELECT COUNT(*) FROM SONG WHERE PATH=?1 AND COALESCE(IS_ISO,0)=1;"
                                      : "SELECT COUNT(*) FROM SONG WHERE PATH=?1 AND (COALESCE(IS_CUE,0)=1 OR COALESCE(IS_ISO,0)=1);", -1, &st, NULL) != SQLITE_OK) return 0;
    sqlite3_bind_text(st, 1, path, -1, SQLITE_STATIC);
    if(sqlite3_step(st) == SQLITE_ROW) n = sqlite3_column_int(st, 0);
    sqlite3_finalize(st);
    return n;
}
int mdb_subtrack_present(const char *const *paths, int npaths, unsigned char *present, int iso_only){
    if(!paths || !present || npaths <= 0) return 0;
    sqlite3 *d = mdb_core_db_ro(); if(!d) return 0;
    const char *tail = iso_only
        ? ") AND COALESCE(IS_ISO,0)=1;"
        : ") AND (COALESCE(IS_CUE,0)=1 OR COALESCE(IS_ISO,0)=1);";
    for(int base = 0; base < npaths; base += MDB_IN_CHUNK){
        int cnt = npaths - base; if(cnt > MDB_IN_CHUNK) cnt = MDB_IN_CHUNK;
        char sql[1024];
        if(!in_query(sql, sizeof sql, "SELECT DISTINCT PATH FROM SONG WHERE PATH IN (", cnt, tail)) return 0;
        sqlite3_stmt *st = NULL;
        if(sqlite3_prepare_v2(d, sql, -1, &st, NULL) != SQLITE_OK) return 0;
        for(int i = 0; i < cnt; i++){
            const char *p = paths[base + i];
            int brc = p ? sqlite3_bind_text(st, i + 1, p, -1, SQLITE_STATIC) : sqlite3_bind_null(st, i + 1);
            if(brc != SQLITE_OK){ sqlite3_finalize(st); return 0; }
        }
        int rc;
        while((rc = sqlite3_step(st)) == SQLITE_ROW){
            const char *p = (const char *)sqlite3_column_text(st, 0);
            if(!p) continue;
            for(int i = 0; i < cnt; i++)
                if(paths[base + i] && !strcmp(paths[base + i], p)) present[base + i] = 1;
        }
        sqlite3_finalize(st);
        if(rc != SQLITE_DONE) return 0;
    }
    return 1;
}
int mdb_subtrack_plan(const char *const *paths, int npaths, mdb_plan_t *plan){
    if(!plan || !paths || npaths <= 0) return 0;
    memset(plan, 0, sizeof *plan);
    sqlite3 *d = mdb_core_db(); if(!d) return 0;
    char sql[6144];
    int cap = 0, n = 0; int *ids = NULL;
    for(int base = 0; base < npaths; base += MDB_IN_CHUNK){
        int cnt = npaths - base; if(cnt > MDB_IN_CHUNK) cnt = MDB_IN_CHUNK;
        int w = snprintf(sql, sizeof sql, "WITH want(pos,path) AS (VALUES ");
        for(int i = 0; i < cnt && w > 0 && w < (int)sizeof sql; i++)
            w += snprintf(sql + w, sizeof sql - (size_t)w, "%s(%d,?%d)", i ? "," : "", i, i + 1);
        if(w > 0 && w < (int)sizeof sql)
            w += snprintf(sql + w, sizeof sql - (size_t)w,
                ") SELECT s.ID FROM want w JOIN SONG s ON s.PATH=w.path "
                "WHERE (COALESCE(s.IS_CUE,0)=1 OR COALESCE(s.IS_ISO,0)=1) ORDER BY w.pos, s.TRACK, s.ID;");
        if(w <= 0 || w >= (int)sizeof sql){ free(ids); return 0; }
        sqlite3_stmt *st = NULL;
        if(sqlite3_prepare_v2(d, sql, -1, &st, NULL) != SQLITE_OK){ free(ids); return 0; }
        for(int i = 0; i < cnt; i++){
            const char *p = paths[base + i];
            int brc = p ? sqlite3_bind_text(st, i + 1, p, -1, SQLITE_STATIC) : sqlite3_bind_null(st, i + 1);
            if(brc != SQLITE_OK){ sqlite3_finalize(st); free(ids); return 0; }
        }
        int rc;
        while((rc = sqlite3_step(st)) == SQLITE_ROW){
            if(n == cap){
                int nc = cap ? cap * 2 : 32; int *ni = realloc(ids, (size_t)nc * sizeof *ids);
                if(!ni){ sqlite3_finalize(st); free(ids); return 0; }
                ids = ni; cap = nc;
            }
            ids[n++] = sqlite3_column_int(st, 0);
        }
        sqlite3_finalize(st);
        if(rc != SQLITE_DONE){ free(ids); return 0; }
    }
    if(n <= 0){ free(ids); return 0; }
    plan->list_type = 5; plan->ids = ids; plan->count = n;
    return 1;
}


int mdb_split_artists(const char *raw, char toks[][MDB_STR], int cap){
    int n = 0;
    char buf[MDB_STR]; snprintf(buf, MDB_STR, "%s", raw);
    char *p = buf, *start = buf;
    while(n < cap){
        if(*p==',' || *p==';' || *p==0){
            char c = *p; *p = 0;
            char tok[MDB_STR]; snprintf(tok, MDB_STR, "%s", start); trim(tok);
            if(tok[0]) snprintf(toks[n++], MDB_STR, "%s", tok);
            if(c==0) break;
            start = p+1;
        }
        p++;
    }
    return n;
}


static int mdb_code4(const char *s){
    unsigned v = 0; int j = 0;
    for(const unsigned char *p = (const unsigned char *)(s ? s : ""); *p && j < 4; p++, j++) v = (v << 8) | (unsigned)(*p >= 'A' && *p <= 'Z' ? *p + 32 : *p);
    for(; j < 4; j++) v <<= 8;
    return (int)(v & 0x7fffffffu);
}
static int mdb_code_name_cmp(int ca, const char *a, int cb, const char *b){
    if(ca != cb) return ca < cb ? -1 : 1;
    int c = strcasecmp(a, b);
    return c ? c : strcmp(a, b);
}
typedef struct { const char *name; int code; } mdb_nc_t;
static int mdb_nc_cmp(const void *a, const void *b){ return strcmp(((const mdb_nc_t*)a)->name, ((const mdb_nc_t*)b)->name); }
static mdb_nc_t *mdb_nc_build(int group, int *n){
    *n = 0;
    mdb_nc_t *t = malloc((size_t)(g_n > 0 ? g_n : 1) * sizeof *t);
    if(!t) return NULL;
    int m = 0;
    for(int i = 0; i < g_n; i++){
        const char *nm = group ? g_songs[i].artist_group : g_songs[i].artist;
        if(!nm[0]) continue;
        t[m].name = nm; t[m].code = group ? g_songs[i].code_group : g_songs[i].code_artist; m++;
    }
    qsort(t, (size_t)m, sizeof *t, mdb_nc_cmp);
    int w = 0;
    for(int i = 0; i < m; i++){
        if(w && !strcmp(t[w-1].name, t[i].name)){ if(t[i].code < t[w-1].code) t[w-1].code = t[i].code; }
        else t[w++] = t[i];
    }
    *n = w;
    return t;
}
static int mdb_nc_code(const mdb_nc_t *t, int n, const char *name){
    mdb_nc_t key = { name, 0 };
    const mdb_nc_t *hit = t ? bsearch(&key, t, (size_t)n, sizeof *t, mdb_nc_cmp) : NULL;
    return hit ? hit->code : mdb_code4(name);
}

typedef struct { const char *al; const char *ar; int idx; int cnt; int first; int code; unsigned h; } mdb_ai_t;
static int mdb_ai_cmp(const void *a, const void *b){
    const mdb_ai_t *x = a, *y = b;
    int c = strcasecmp(x->al, y->al);
    if(!c) c = strcmp(x->al, y->al);
    if(!c) c = (x->h > y->h) - (x->h < y->h);
    return c ? c : (x->idx > y->idx) - (x->idx < y->idx);
}
static int mdb_ai_code_cmp(const void *a, const void *b){
    const mdb_ai_t *x = a, *y = b;
    return mdb_code_name_cmp(x->code, x->al, y->code, y->al);
}
int mdb_albums(char names[][MDB_STR], char artists[][MDB_STR], int *counts, int cap){
    if(g_calb_n < 0){
        mdb_ai_t *tmp = malloc((size_t)(g_n>0?g_n:1) * sizeof *tmp);
        if(!tmp) return 0;
        int m = 0;
        for(int i=0;i<g_n;i++) if(g_songs[i].album[0]){
            tmp[m].al=g_songs[i].album; tmp[m].ar=g_songs[i].artist; tmp[m].idx=i; tmp[m].cnt=1; tmp[m].first=i; tmp[m].code=g_songs[i].code_album; tmp[m].h=g_songs[i].album_h; m++; }
        qsort(tmp, (size_t)m, sizeof *tmp, mdb_ai_cmp);
        int n = 0;
        for(int i=0;i<m;i++){
            if(n>0 && !strcmp(tmp[i].al, tmp[n-1].al) && tmp[i].h == tmp[n-1].h){
                tmp[n-1].cnt++;
                if(tmp[i].idx < tmp[n-1].first) tmp[n-1].first = tmp[i].idx;
                if(tmp[i].code < tmp[n-1].code) tmp[n-1].code = tmp[i].code;
            } else tmp[n++] = tmp[i];
        }
        qsort(tmp, (size_t)n, sizeof *tmp, mdb_ai_code_cmp);
        g_calb=malloc((size_t)(n>0?n:1)*MDB_STR); g_calb_ar=malloc((size_t)(n>0?n:1)*MDB_STR); g_calb_ct=malloc((size_t)(n>0?n:1)*sizeof(int));
        g_calb_rep=malloc((size_t)(n>0?n:1)*sizeof(int));
        if(g_calb && g_calb_ar && g_calb_ct && g_calb_rep){
            for(int i=0;i<n;i++){ snprintf(g_calb[i],MDB_STR,"%s",tmp[i].al); snprintf(g_calb_ar[i],MDB_STR,"%s",tmp[i].ar); g_calb_ct[i]=tmp[i].cnt;
                                  g_calb_rep[i]=g_songs[tmp[i].first].id; }
            g_calb_n=n;
        } else { free(g_calb); free(g_calb_ar); free(g_calb_ct); free(g_calb_rep); g_calb=NULL; g_calb_ar=NULL; g_calb_ct=NULL; g_calb_rep=NULL; free(tmp); return 0; }
        free(tmp);
    }
    int n = g_calb_n < cap ? g_calb_n : cap;
    if(n>0){ memcpy(names,g_calb,(size_t)n*MDB_STR); memcpy(artists,g_calb_ar,(size_t)n*MDB_STR); memcpy(counts,g_calb_ct,(size_t)n*sizeof(int)); }
    return n;
}

int mdb_album_rep_ids(int *out, int cap){
    if(g_calb_n < 0) mdb_albums(NULL, NULL, NULL, 0);
    if(g_calb_n <= 0 || !g_calb_rep || !out) return 0;
    int n = g_calb_n < cap ? g_calb_n : cap;
    memcpy(out, g_calb_rep, (size_t)n * sizeof *out);
    return n;
}

int mdb_album_count(void){
    if(g_calb_n < 0) mdb_albums(NULL, NULL, NULL, 0);
    return g_calb_n;
}

static int mdb_name_ci_cmp(const void *a, const void *b){ return strcasecmp((const char*)a, (const char*)b); }

static int mdb_name_ci_exact_cmp(const void *a, const void *b){
    int c = strcasecmp((const char*)a, (const char*)b);
    return c ? c : strcmp((const char*)a, (const char*)b);
}
static int mdb_named_code_cmp(const void *a, const void *b){
    const mdb_nc_t *x = a, *y = b;
    return mdb_code_name_cmp(x->code, x->name, y->code, y->name);
}
static void mdb_order_names_by_code(char (*buf)[MDB_STR], int n, int group){
    if(n < 2) return;
    int tn = 0; mdb_nc_t *tbl = mdb_nc_build(group, &tn);
    mdb_nc_t *arr = malloc((size_t)n * sizeof *arr);
    char (*out)[MDB_STR] = malloc((size_t)n * MDB_STR);
    if(arr && out){
        for(int i = 0; i < n; i++){ arr[i].name = buf[i]; arr[i].code = mdb_nc_code(tbl, tn, buf[i]); }
        qsort(arr, (size_t)n, sizeof *arr, mdb_named_code_cmp);
        for(int i = 0; i < n; i++) memcpy(out[i], arr[i].name, MDB_STR);
        memcpy(buf, out, (size_t)n * MDB_STR);
    }
    free(arr); free(out); free(tbl);
}
void mdb_set_artist_mode(int album_artist){
    album_artist = album_artist ? 1 : 0;
    if(album_artist == g_artist_mode) return;
    g_artist_mode = album_artist;
    free(g_cart); g_cart = NULL; g_cart_n = -1;
}
int mdb_artist_mode(void){ return g_artist_mode; }

static int artist_credited(const char *raw, const char *artist);
int mdb_artist_missing(const char *key){
    return !key || key[strspn(key, " \t\r\n\v\f")] == 0;
}
static int artist_has(const mdb_song_t *s, const char *key){
    const char *raw = g_artist_mode ? s->artist_group : s->artist;
    if(!key[0]) return mdb_artist_missing(raw);
    return g_artist_mode ? !strcmp(raw, key) : artist_credited(raw, key);
}

int mdb_artists(char names[][MDB_STR], int cap){
    if(g_cart_n < 0 && g_artist_mode){
        char (*buf)[MDB_STR] = malloc((size_t)(g_n > 0 ? g_n : 1) * MDB_STR);
        if(!buf) return 0;
        int n = 0;
        for(int i = 0; i < g_n; i++){
            if(mdb_artist_missing(g_songs[i].artist_group)) memset(buf[n++], 0, MDB_STR);
            else memcpy(buf[n++], g_songs[i].artist_group, MDB_STR);
        }
        qsort(buf, (size_t)n, MDB_STR, mdb_name_ci_exact_cmp);
        int w = 0;
        for(int i = 0; i < n; i++)
            if(w == 0 || strcmp(buf[w-1], buf[i]) != 0){ if(w != i) memcpy(buf[w], buf[i], MDB_STR); w++; }
        mdb_order_names_by_code(buf, w, 1);
        g_cart = malloc((size_t)(w > 0 ? w : 1) * MDB_STR);
        if(g_cart){ if(w) memcpy(g_cart, buf, (size_t)w * MDB_STR); g_cart_n = w; }
        free(buf);
        if(g_cart_n < 0) return 0;
    }
    if(g_cart_n < 0){
        long maxtok = 0;
        for(int i=0;i<g_n;i++){
            int c=1; for(const char *p=g_songs[i].artist; *p; p++) if(*p==','||*p==';') c++;
            maxtok += c;
        }
        char (*buf)[MDB_STR] = malloc((size_t)(maxtok>0?maxtok:1) * MDB_STR);
        if(!buf) return 0;
        int n = 0;
        for(int i=0;i<g_n && n<maxtok;i++){
            if(mdb_artist_missing(g_songs[i].artist)) memset(buf[n++], 0, MDB_STR);
            else n += mdb_split_artists(g_songs[i].artist, buf + n, (int)(maxtok - n));
        }
        qsort(buf, (size_t)n, MDB_STR, mdb_name_ci_cmp);
        int w = 0;
        for(int i=0;i<n;i++)
            if(w==0 || strcasecmp(buf[w-1], buf[i]) != 0){
                if(w != i) memcpy(buf[w], buf[i], MDB_STR);
                w++;
            }
        mdb_order_names_by_code(buf, w, 0);
        g_cart = malloc((size_t)(w>0?w:1) * MDB_STR);
        if(g_cart){ if(w) memcpy(g_cart, buf, (size_t)w * MDB_STR); g_cart_n = w; }
        free(buf);
        if(g_cart_n < 0) return 0;
    }
    int n = g_cart_n < cap ? g_cart_n : cap;
    if(n>0) memcpy(names, g_cart, (size_t)n * MDB_STR);
    return n;
}

int mdb_artist_count(void){
    if(g_cart_n < 0){ char dummy[MDB_STR]; mdb_artists((char (*)[MDB_STR])dummy, 0); }
    return g_cart_n < 0 ? 0 : g_cart_n;
}

typedef struct { const char *name; int code; int count; } mdb_gn_t;
static int mdb_gn_ci_cmp(const void *a, const void *b){ return strcasecmp(((const mdb_gn_t*)a)->name, ((const mdb_gn_t*)b)->name); }
static int mdb_gn_code_cmp(const void *a, const void *b){
    const mdb_gn_t *x = a, *y = b;
    return mdb_code_name_cmp(x->code, x->name, y->code, y->name);
}
int mdb_genres(char names[][MDB_STR], int *counts, int cap){
    if(g_cgen_n < 0){
        mdb_gn_t *tmp = malloc((size_t)(g_n>0?g_n:1) * sizeof *tmp);
        if(!tmp) return 0;
        int m=0;
        for(int i=0;i<g_n;i++) if(g_songs[i].genre[0]){ tmp[m].name=g_songs[i].genre; tmp[m].code=g_songs[i].code_genre; tmp[m].count=1; m++; }
        qsort(tmp, (size_t)m, sizeof *tmp, mdb_gn_ci_cmp);
        int n=0;
        for(int i=0;i<m;i++){
            if(n>0 && !strcasecmp(tmp[i].name, tmp[n-1].name)){ tmp[n-1].count++; if(tmp[i].code < tmp[n-1].code) tmp[n-1].code = tmp[i].code; }
            else tmp[n++] = tmp[i];
        }
        qsort(tmp, (size_t)n, sizeof *tmp, mdb_gn_code_cmp);
        g_cgen=malloc((size_t)(n>0?n:1)*MDB_STR); g_cgen_ct=malloc((size_t)(n>0?n:1)*sizeof(int));
        if(g_cgen && g_cgen_ct){
            for(int i=0;i<n;i++){ snprintf(g_cgen[i],MDB_STR,"%s",tmp[i].name); g_cgen_ct[i]=tmp[i].count; }
            g_cgen_n=n;
        }
        else { free(g_cgen); free(g_cgen_ct); g_cgen=NULL; g_cgen_ct=NULL; free(tmp); return 0; }
        free(tmp);
    }
    int n = g_cgen_n < cap ? g_cgen_n : cap;
    if(n>0){ memcpy(names,g_cgen,(size_t)n*MDB_STR); memcpy(counts,g_cgen_ct,(size_t)n*sizeof(int)); }
    return n;
}

int mdb_genre_count(void){
    if(g_cgen_n < 0) mdb_genres(NULL, NULL, 0);
    return g_cgen_n > 0 ? g_cgen_n : 0;
}

int mdb_genre_songs(const char *genre, const mdb_song_t **out, int cap){
    int n = 0;
    for(int i=0;i<g_n && n<cap;i++)
        if(!strcasecmp(g_songs[i].genre, genre)) out[n++] = &g_songs[i];
    return n;
}

typedef struct { int disc, track, ord; const mdb_song_t *s; } alb_key_t;
static int alb_cmp(const void *a, const void *b){
    const alb_key_t *x = a, *y = b;
    if(x->disc  != y->disc ) return (x->disc  < y->disc ) ? -1 : 1;
    if(x->track != y->track) return (x->track < y->track) ? -1 : 1;
    return x->ord - y->ord;
}

int mdb_album_track_ids(const char *album, int *ids, int cap){
    int n = 0;
    for(int i=0;i<g_n && n<cap;i++) if(!strcmp(g_songs[i].album, album)) ids[n++] = g_songs[i].id;
    return n;
}

static int alb_id_cmp(const void *a, const void *b){
    const alb_key_t *x = a, *y = b;
    return (x->s->id > y->s->id) - (x->s->id < y->s->id);
}
static int alb_id_find(const void *a, const void *b){
    int id = *(const int *)a;
    const alb_key_t *k = b;
    return (id > k->s->id) - (id < k->s->id);
}
static void alb_read_each(sqlite3 *d, alb_key_t *k, int n){
    sqlite3_stmt *st = NULL;
    if(sqlite3_prepare_v2(d, "SELECT DISC,TRACK FROM SONG WHERE ID=?;", -1, &st, NULL) != SQLITE_OK) st = NULL;
    for(int i=0;i<n;i++){
        if(k[i].disc) continue;
        int disc = 0, track = 0;
        if(st){
            sqlite3_reset(st);
            sqlite3_bind_int(st, 1, k[i].s->id);
            if(sqlite3_step(st) == SQLITE_ROW){ disc = sqlite3_column_int(st,0); track = sqlite3_column_int(st,1); }
        }
        k[i].disc  = (disc  > 0) ? disc  : INT_MAX;
        k[i].track = (track > 0) ? track : INT_MAX;
    }
    if(st) sqlite3_finalize(st);
}
int mdb_album_songs(const char *album, const mdb_song_t **out, int cap){
    if(cap <= 0) return 0;
    int n = 0;
    for(int i=0;i<g_n && n<cap;i++)
        if(!strcmp(g_songs[i].album, album)) out[n++] = &g_songs[i];
    if(n <= 1) return n;
    sqlite3 *d = mdb_core_db(); if(!d) return n;
    alb_key_t *k = malloc((size_t)n * sizeof *k);
    if(!k) return n;
    for(int i=0;i<n;i++){ k[i].disc = 0; k[i].track = INT_MAX; k[i].ord = i; k[i].s = out[i]; }
    size_t size = (size_t)n > ((size_t)-1 - 64) / 12 ? 0 : (size_t)n * 12 + 64;
    char *sql = size ? malloc(size) : NULL;
    sqlite3_stmt *st = NULL;
    int rc = SQLITE_ERROR;
    if(sql){
        size_t used = (size_t)snprintf(sql, size, "SELECT ID,DISC,TRACK FROM SONG WHERE ID IN (");
        for(int i=0;i<n;i++) used += (size_t)snprintf(sql + used, size - used, "%s%d", i ? "," : "", out[i]->id);
        snprintf(sql + used, size - used, ");");
        if(sqlite3_prepare_v2(d, sql, -1, &st, NULL) != SQLITE_OK) st = NULL;
        free(sql);
    }
    if(st){
        qsort(k, (size_t)n, sizeof *k, alb_id_cmp);
        while((rc = sqlite3_step(st)) == SQLITE_ROW){
            int id = sqlite3_column_int(st, 0);
            alb_key_t *hit = bsearch(&id, k, (size_t)n, sizeof *k, alb_id_find);
            if(hit){
                int disc = sqlite3_column_int(st, 1), track = sqlite3_column_int(st, 2);
                hit->disc = disc > 0 ? disc : INT_MAX;
                hit->track = track > 0 ? track : INT_MAX;
            }
        }
        sqlite3_finalize(st);
    }
    if(rc == SQLITE_DONE){ for(int i=0;i<n;i++) if(!k[i].disc) k[i].disc = INT_MAX; }
    else alb_read_each(d, k, n);
    qsort(k, (size_t)n, sizeof *k, alb_cmp);
    for(int i=0;i<n;i++) out[i] = k[i].s;
    free(k);
    return n;
}

static int artist_credited(const char *raw, const char *artist){
    size_t alen = strlen(artist);
    for(const char *s = raw; *s; ){
        while(*s==' '||*s=='\t') s++;
        const char *start = s;
        while(*s && *s!=',' && *s!=';') s++;
        const char *end = s;
        while(end>start && (end[-1]==' '||end[-1]=='\t'||end[-1]=='\r'||end[-1]=='\n')) end--;
        if((size_t)(end-start)==alen && alen && strncasecmp(start, artist, alen)==0) return 1;
        if(*s) s++;
    }
    return 0;
}

int mdb_artist_songs(const char *artist, const mdb_song_t **out, int cap){
    int n = 0;
    for(int i=0;i<g_n && n<cap;i++)
        if(artist && artist_has(&g_songs[i], artist))
            out[n++] = &g_songs[i];
    return n;
}
int mdb_artist_plan(const char *key, mdb_plan_t *plan){
    if(!key || !plan) return 0;
    memset(plan, 0, sizeof *plan);
    if(!key[0]){
        int n = 0;
        for(int i = 0; i < g_n; i++) if(artist_has(&g_songs[i], key)) n++;
        if(!n) return 0;
        plan->ids = malloc((size_t)n * sizeof *plan->ids);
        if(!plan->ids) return 0;
        for(int i = 0; i < g_n; i++) if(artist_has(&g_songs[i], key)) plan->ids[plan->count++] = g_songs[i].id;
        plan->list_type = 5;
        return 1;
    }
    int n = 0;
    for(int i = 0; i < g_n; i++) if(!strcmp(g_songs[i].artist_group, key)) n++;
    if(n <= 0) return 0;
    int *a = malloc((size_t)n * sizeof *a), *b = malloc((size_t)(n + 1) * sizeof *b);
    if(!a || !b){ free(a); free(b); return 0; }
    int k = 0;
    for(int i = 0; i < g_n && k < n; i++) if(!strcmp(g_songs[i].artist_group, key)) a[k++] = g_songs[i].id;
    int m = -1;
    sqlite3 *d = mdb_core_db();
    sqlite3_stmt *st;
    if(d && sqlite3_prepare_v2(d, "SELECT ID FROM SONG WHERE (ALBUM_ARTIST=?1 OR (ALBUM_ARTIST IS NULL AND ARTIST=?1)) ORDER BY "
        "CASE WHEN IS_CUE=0 AND IS_ISO=0 THEN 1 WHEN IS_CUE=1 OR IS_ISO=1 THEN 2 END,"
        "CASE WHEN (IS_CUE=0 AND IS_ISO=0) THEN CASE WHEN TITLE IS NOT NULL THEN TITLE_CODE ELSE NAME_CODE END END,"
        "CASE WHEN (IS_CUE=1 OR IS_ISO=1) THEN NAME_CODE END,"
        "CASE WHEN (IS_CUE=1 OR IS_ISO=1) THEN ID END,"
        "CASE WHEN (IS_CUE=1 OR IS_ISO=1) THEN TRACK END;",
                               -1, &st, NULL) == SQLITE_OK){
        sqlite3_bind_text(st, 1, key, -1, SQLITE_STATIC);
        int rc; m = 0;
        while((rc = sqlite3_step(st)) == SQLITE_ROW){ if(m < n + 1) b[m] = sqlite3_column_int(st, 0); m++; }
        sqlite3_finalize(st);
        if(rc != SQLITE_DONE) m = -1;
    }
    int same = m == n;
    if(same){
        qsort(a, (size_t)n, sizeof *a, mdb_id_cmp);
        for(int i = 0; same && i < n; i++)
            same = bsearch(&b[i], a, (size_t)n, sizeof *a, mdb_id_cmp) != NULL;
    }
    if(same && sysconfig_get(SC_ARTIST_CLASS) == 1 && strlen(key) < MDB_STR - 1 && strlen(key) < sizeof plan->name){
        plan->list_type = 2; snprintf(plan->name, sizeof plan->name, "%s", key);
        memcpy(a, b, (size_t)n * sizeof *a);
    } else {
        plan->list_type = 5; plan->name[0] = 0;
        if(m == n){
            k = 0;
            for(int i = 0; i < g_n && k < n; i++) if(!strcmp(g_songs[i].artist_group, key)) a[k++] = g_songs[i].id;
        }
    }
    free(b);
    plan->ids = a; plan->count = n;
    return 1;
}

static int scope_has(int kind, const mdb_song_t *s, const char *key){
    if(kind == MDB_SCOPE_GENRE) return !strcasecmp(s->genre, key);
    return artist_has(s, key);
}
static int scope_song_cmp(const void *a, const void *b){
    const mdb_song_t *x = *(const mdb_song_t *const *)a, *y = *(const mdb_song_t *const *)b;
    int c = (x->code_album == 0 && y->code_album == 0) ? strcmp(x->album, y->album)
          : mdb_code_name_cmp(x->code_album, x->album, y->code_album, y->album);
    return c ? c : (x < y ? -1 : x > y);
}
static int scope_id_cmp(const void *a, const void *b){
    int x = (*(const mdb_song_t *const *)a)->id, y = (*(const mdb_song_t *const *)b)->id;
    return (x > y) - (x < y);
}
int mdb_scope_albums(int kind, const char *key, char names[][MDB_STR], char artists[][MDB_STR], int *counts, int cap){
    if(!key || (!key[0] && kind != MDB_SCOPE_ARTIST)) return 0;
    const mdb_song_t **tmp = malloc((size_t)(g_n > 0 ? g_n : 1) * sizeof *tmp);
    if(!tmp) return 0;
    int m = 0;
    for(int i = 0; i < g_n; i++) if(g_songs[i].album[0] && scope_has(kind, &g_songs[i], key)) tmp[m++] = &g_songs[i];
    qsort(tmp, (size_t)m, sizeof *tmp, scope_song_cmp);
    int n = 0;
    for(int i = 0; i < m; ){
        int j = i + 1;
        while(j < m && !strcmp(tmp[j]->album, tmp[i]->album)) j++;
        if(names && n < cap){
            snprintf(names[n], MDB_STR, "%s", tmp[i]->album);
            if(artists) snprintf(artists[n], MDB_STR, "%s", tmp[i]->artist);
            if(counts)  counts[n] = j - i;
        }
        n++; i = j;
    }
    free(tmp);
    return n;
}
static int scope_album_rows(int kind, const char *key, const char *album, const mdb_song_t **out, int cap, int *exact){
    if(exact) *exact = 0;
    if(!key || (!key[0] && kind != MDB_SCOPE_ARTIST) || !album || !album[0]) return 0;
    const mdb_song_t **cand = malloc((size_t)(g_n > 0 ? g_n : 1) * sizeof *cand);
    if(!cand) return 0;
    int n = 0;
    for(int i = 0; i < g_n; i++) if(!strcmp(g_songs[i].album, album) && scope_has(kind, &g_songs[i], key)) cand[n++] = &g_songs[i];
    if(n == 0){ free(cand); return 0; }
    const mdb_song_t **srt = malloc((size_t)n * sizeof *srt), **ord = malloc((size_t)n * sizeof *ord);
    const mdb_song_t **use = cand;
    if(srt && ord){
        memcpy(srt, cand, (size_t)n * sizeof *srt);
        qsort(srt, (size_t)n, sizeof *srt, scope_id_cmp);
        sqlite3 *d = mdb_core_db();
        sqlite3_stmt *st;
        if(d && sqlite3_prepare_v2(d, "SELECT ID FROM SONG WHERE trim(ALBUM, ' ' || char(9,10,13)) = ?1 ORDER BY "
                                      MDB_ALBUM_ORDER ";", -1, &st, NULL) == SQLITE_OK){
            sqlite3_bind_text(st, 1, album, -1, SQLITE_STATIC);
            int k = 0, rc;
            while((rc = sqlite3_step(st)) == SQLITE_ROW){
                mdb_song_t probe; probe.id = sqlite3_column_int(st, 0);
                const mdb_song_t *pp = &probe;
                const mdb_song_t **hit = bsearch(&pp, srt, (size_t)n, sizeof *srt, scope_id_cmp);
                if(hit && k < n) ord[k++] = *hit;
            }
            sqlite3_finalize(st);
            if(rc == SQLITE_DONE && k == n){ use = ord; if(exact) *exact = 1; }
        }
    }
    int w = n < cap ? n : cap;
    if(out) for(int i = 0; i < w; i++) out[i] = use[i];
    free(cand); free(srt); free(ord);
    return out ? w : n;
}
int mdb_scope_album_songs(int kind, const char *key, const char *album, const mdb_song_t **out, int cap){
    return scope_album_rows(kind, key, album, out, cap, NULL);
}
int mdb_scope_album_plan(int kind, const char *key, const char *album, mdb_plan_t *plan){
    if(!plan) return 0;
    memset(plan, 0, sizeof *plan);
    if(!key || (!key[0] && kind != MDB_SCOPE_ARTIST) || !album || !album[0]) return 0;
    int n = scope_album_rows(kind, key, album, NULL, 0, NULL);
    if(n <= 0) return 0;
    const mdb_song_t **rows = malloc((size_t)n * sizeof *rows);
    int *a = malloc((size_t)n * sizeof *a), *b = malloc((size_t)(n + 1) * sizeof *b);
    int exact = 0;
    if(!rows || !a || !b || scope_album_rows(kind, key, album, rows, n, &exact) != n){ free(rows); free(a); free(b); return 0; }
    for(int i = 0; i < n; i++) a[i] = rows[i]->id;
    free(rows);
    plan->list_type = 5;
    int quotable = key[0] && !strchr(key, '"') && !strchr(album, '"') && strlen(key) < MDB_TYPE7_MAX && strlen(album) < MDB_TYPE7_MAX;
    const char *where = NULL, *fmt = NULL; int lt = 0;
    if(kind == MDB_SCOPE_GENRE){
        where = "GENRE=?1 AND ALBUM=?2"; lt = 8; fmt = "{\"style\":\"%s\", \"album\":\"%s\"}";
    } else {
        int cls = sysconfig_get(SC_ARTIST_CLASS);
        if(cls >= 0){
            where = cls == 1 ? "(ALBUM_ARTIST=?1 OR (ALBUM_ARTIST IS NULL AND ARTIST=?1)) AND ALBUM=?2" : "ARTIST=?1 AND ALBUM=?2";
            lt = 7; fmt = "{\"artist\":\"%s\", \"album\":\"%s\"}";
        }
    }
    if(exact && quotable && where){
        int m = ids_ordered(where, key, 0, album, 0, b, n + 1);
        if(m >= 0 && same_seq(a, n, b, m)){
            int w = snprintf(plan->name, sizeof plan->name, fmt, key, album);
            if(w > 0 && w < (int)sizeof plan->name) plan->list_type = lt;
        }
    }
    if(plan->list_type == 5) plan->name[0] = 0;
    free(b);
    plan->ids = a; plan->count = n;
    return 1;
}

#define MDB_FAV_ORDER \
    "CASE WHEN IS_CUE=0 AND IS_ISO=0 THEN 1 WHEN IS_CUE=1 OR IS_ISO=1 THEN 2 END," \
    "CASE WHEN (IS_CUE=0 AND IS_ISO=0) THEN CASE WHEN TITLE IS NOT NULL THEN TITLE_CODE ELSE NAME_CODE END END," \
    "CASE WHEN (IS_CUE=1 OR IS_ISO=1) THEN NAME_CODE END," \
    "CASE WHEN (IS_CUE=1 OR IS_ISO=1) THEN ID END," \
    "CASE WHEN (IS_CUE=1 OR IS_ISO=1) THEN TRACK END"
int mdb_favorites(mdb_song_t *out, int cap, int stock_order){
    sqlite3 *d = mdb_core_db(); if(!d) return 0;
    sqlite3_stmt *st;
    char sql[1400];
    snprintf(sql, sizeof sql,
        "SELECT IFNULL(TITLE,IFNULL(NAME,'Untitled')),IFNULL(ARTIST,''),IFNULL(ALBUM,''),"
        "IFNULL(DURATION,0),COALESCE("
        "(SELECT S.ID FROM SONG S WHERE S.PATH=MY_LOVE.PATH AND COALESCE(S.IS_CUE,0)=COALESCE(MY_LOVE.IS_CUE,0) "
        "AND COALESCE(S.IS_ISO,0)=COALESCE(MY_LOVE.IS_ISO,0) AND COALESCE(S.TRACK,0)=COALESCE(MY_LOVE.TRACK,0) LIMIT 1),"
        "(SELECT S.ID FROM SONG S WHERE S.PATH=MY_LOVE.PATH AND COALESCE(S.IS_CUE,0)=0 AND COALESCE(S.IS_ISO,0)=0 LIMIT 1),"
        "(SELECT S.ID FROM SONG S WHERE S.PATH=MY_LOVE.PATH ORDER BY S.TRACK, S.ID LIMIT 1)),ID "
        "FROM MY_LOVE WHERE PATH NOT LIKE '%%.m4b' ORDER BY %s;",
        stock_order ? MDB_FAV_ORDER : "1 COLLATE NOCASE");
    if(sqlite3_prepare_v2(d, sql, -1, &st, NULL) != SQLITE_OK) return 0;
    int n=0;
    while(n<cap && sqlite3_step(st) == SQLITE_ROW){
        mdb_song_t *s = &out[n++];
        snprintf(s->title,  MDB_STR, "%s", colt(st,0));
        snprintf(s->artist, MDB_STR, "%s", colt(st,1));
        snprintf(s->album,  MDB_STR, "%s", colt(st,2));
        s->album_h = album_hash(colt(st,2));
        s->dur_ms = sqlite3_column_int(st,3);
        s->id     = sqlite3_column_int(st,4);
        s->love_id = sqlite3_column_int(st,5);
        s->genre[0] = 0;
        trim(s->title); trim(s->artist); trim(s->album);
    }
    sqlite3_finalize(st); return n;
}

int mdb_favorite_count(void){
    sqlite3 *d = mdb_core_db(); if(!d) return -1;
    sqlite3_stmt *st; int n = -1;
    if(sqlite3_prepare_v2(d, "SELECT COUNT(*) FROM MY_LOVE WHERE PATH NOT LIKE '%.m4b';", -1, &st, NULL) != SQLITE_OK) return -1;
    if(sqlite3_step(st) == SQLITE_ROW) n = sqlite3_column_int(st, 0);
    sqlite3_finalize(st); return n;
}
int mdb_love_path(int love_id, char *out, int cap){
    if(cap > 0) out[0] = 0;
    sqlite3 *d = mdb_core_db(); if(!d || love_id <= 0 || cap <= 0) return 0;
    sqlite3_stmt *st;
    if(sqlite3_prepare_v2(d, "SELECT PATH FROM MY_LOVE WHERE ID=?1;", -1, &st, NULL) != SQLITE_OK) return 0;
    sqlite3_bind_int(st, 1, love_id);
    int ok = 0;
    if(sqlite3_step(st) == SQLITE_ROW){ snprintf(out, cap, "%s", colt(st,0)); ok = out[0] != 0; }
    sqlite3_finalize(st); return ok;
}

int mdb_record_play(const char *path){
    if(!path || !path[0]) return 0;
    sqlite3 *d = mdb_core_db(); if(!d) return 0;
    sqlite3_stmt *st;
    if(sqlite3_prepare_v2(d,
        "INSERT INTO PLAY_STATS(PATH,PLAYS,LAST_PLAYED) VALUES(?1,1,?2) "
        "ON CONFLICT(PATH) DO UPDATE SET PLAYS=PLAYS+1, LAST_PLAYED=?2;", -1, &st, NULL) != SQLITE_OK) return 0;
    sqlite3_bind_text (st, 1, path, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, 2, (sqlite3_int64)time(NULL));
    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    return rc == SQLITE_DONE;
}
static int mdb_stats_list(mdb_song_t *out, int cap, int by_recent){
    sqlite3 *d = mdb_core_db(); if(!d) return 0;
    sqlite3_stmt *st;
    const char *sql = by_recent
      ? "SELECT IFNULL(S.TITLE,IFNULL(S.NAME,'Untitled')),IFNULL(S.ARTIST,''),IFNULL(S.ALBUM,''),"
        "IFNULL(S.DURATION,0),S.ID FROM PLAY_STATS P JOIN SONG S ON S.PATH=P.PATH "
        "WHERE S.PATH NOT LIKE '%.m4b' ORDER BY P.LAST_PLAYED DESC LIMIT ?1;"
      : "SELECT IFNULL(S.TITLE,IFNULL(S.NAME,'Untitled')),IFNULL(S.ARTIST,''),IFNULL(S.ALBUM,''),"
        "IFNULL(S.DURATION,0),S.ID FROM PLAY_STATS P JOIN SONG S ON S.PATH=P.PATH "
        "WHERE P.PLAYS>0 AND S.PATH NOT LIKE '%.m4b' ORDER BY P.PLAYS DESC, P.LAST_PLAYED DESC LIMIT ?1;";
    if(sqlite3_prepare_v2(d, sql, -1, &st, NULL) != SQLITE_OK) return 0;
    sqlite3_bind_int(st, 1, cap);
    int n=0;
    while(n<cap && sqlite3_step(st) == SQLITE_ROW){
        mdb_song_t *s = &out[n++];
        snprintf(s->title,  MDB_STR, "%s", colt(st,0));
        snprintf(s->artist, MDB_STR, "%s", colt(st,1));
        snprintf(s->album,  MDB_STR, "%s", colt(st,2));
        s->album_h = album_hash(colt(st,2));
        s->dur_ms = sqlite3_column_int(st,3);
        s->id     = sqlite3_column_int(st,4);
        s->genre[0] = 0;
        trim(s->title); trim(s->artist); trim(s->album);
    }
    sqlite3_finalize(st); return n;
}
int mdb_stats_count(int by_recent){
    sqlite3 *d = mdb_core_db(); if(!d) return -1;
    sqlite3_stmt *st;
    const char *sql = by_recent
        ? "SELECT COUNT(*) FROM PLAY_STATS P JOIN SONG S ON S.PATH=P.PATH WHERE S.PATH NOT LIKE '%.m4b';"
        : "SELECT COUNT(*) FROM PLAY_STATS P JOIN SONG S ON S.PATH=P.PATH WHERE P.PLAYS>0 AND S.PATH NOT LIKE '%.m4b';";
    if(sqlite3_prepare_v2(d, sql, -1, &st, NULL) != SQLITE_OK) return -1;
    int n = sqlite3_step(st) == SQLITE_ROW ? sqlite3_column_int(st, 0) : -1;
    sqlite3_finalize(st);
    return n;
}
int mdb_mostplayed(mdb_song_t *out, int cap){ return mdb_stats_list(out, cap, 0); }
int mdb_recent(mdb_song_t *out, int cap){ return mdb_stats_list(out, cap, 1); }

int mdb_song_genre(const char *path, int track, char *out, int cap){
    if(cap > 0) out[0] = 0;
    sqlite3 *d = mdb_core_db_ro(); if(!d || !path || !path[0] || cap <= 0) return 0;
    sqlite3_stmt *st; int found = 0;
    if(sqlite3_prepare_v2(d, track > 0 ? "SELECT IFNULL(GENRE,'') FROM SONG WHERE PATH=?1 AND TRACK=?2 AND (IS_CUE=1 OR IS_ISO=1) ORDER BY ID LIMIT 1;"
                                       : "SELECT IFNULL(GENRE,'') FROM SONG WHERE PATH=?1 ORDER BY ID LIMIT 1;", -1, &st, NULL) != SQLITE_OK) return 0;
    sqlite3_bind_text(st, 1, path, -1, SQLITE_STATIC);
    if(track > 0) sqlite3_bind_int(st, 2, track);
    if(sqlite3_step(st) == SQLITE_ROW){ snprintf(out, (size_t)cap, "%s", colt(st, 0)); found = 1; }
    sqlite3_finalize(st);
    return found;
}

int mdb_is_book_path(const char *path){
    if(!DISKOS_AUDIOBOOKS) return 0;
    if(!path) return 0;
    size_t n = strlen(path);
    return n > 4 && !strcasecmp(path + n - 4, ".m4b");
}

int mdb_books(book_t *out, int max){
    if(max <= 0) return 0;
    sqlite3 *d = mdb_core_db(); if(!d) return -1;
    sqlite3_stmt *st;
    const char *sql =
        "SELECT S.ID, IFNULL(S.TITLE,IFNULL(S.NAME,'Untitled')), IFNULL(S.ARTIST,''), S.PATH, "
        "IFNULL(B.POSITION_MS,0), IFNULL(B.COMPLETED,0) "
        "FROM BOOKS S LEFT JOIN BOOK_PROGRESS B ON B.BOOK_KEY = S.PATH "
        "ORDER BY IFNULL(B.UPDATED_AT,0) DESC, IFNULL(S.ADD_TIME,0) DESC, S.ID DESC;";
    if(sqlite3_prepare_v2(d, sql, -1, &st, NULL) != SQLITE_OK) return -1;
    int n = 0, rc;
    while(n < max && (rc = sqlite3_step(st)) == SQLITE_ROW){
        book_t *b = &out[n++];
        b->id = sqlite3_column_int(st, 0);
        snprintf(b->title,  MDB_STR, "%s", colt(st, 1));
        snprintf(b->author, MDB_STR, "%s", colt(st, 2));
        snprintf(b->path, sizeof b->path, "%s", colt(st, 3));
        b->position_ms = (long)sqlite3_column_int64(st, 4);
        b->completed   = sqlite3_column_int(st, 5);
        trim(b->title); trim(b->author);
    }
    int err = (n == 0 && rc != SQLITE_DONE && rc != SQLITE_ROW);
    sqlite3_finalize(st);
    return err ? -1 : n;
}

int mdb_book_progress(const char *key, char *member_out, int member_cap, long *position_ms, int *completed_out, long *updated_out){
    if(completed_out) *completed_out = 0;
    if(updated_out) *updated_out = 0;
    if(!key) return -1;
    sqlite3 *d = mdb_core_db(); if(!d) return -1;
    sqlite3_stmt *st; int found = 0;
    if(sqlite3_prepare_v2(d, "SELECT MEMBER_PATH,POSITION_MS,COMPLETED,UPDATED_AT FROM BOOK_PROGRESS WHERE BOOK_KEY=? LIMIT 1;", -1, &st, NULL) != SQLITE_OK)
        return -1;
    sqlite3_bind_text(st, 1, key, -1, SQLITE_STATIC);
    int rc = sqlite3_step(st);
    if(rc == SQLITE_ROW){
        if(member_out && member_cap > 0) snprintf(member_out, (size_t)member_cap, "%s", colt(st, 0));
        if(position_ms) *position_ms = (long)sqlite3_column_int64(st, 1);
        if(completed_out) *completed_out = sqlite3_column_int(st, 2);
        if(updated_out) *updated_out = (long)sqlite3_column_int64(st, 3);
        found = 1;
    } else if(rc != SQLITE_DONE){
        found = -1;
    }
    sqlite3_finalize(st);
    return found;
}

int mdb_book_save(const char *key, const char *member_path, long position_ms, int completed){
    if(!key || !member_path) return 0;
    sqlite3 *d = mdb_core_db(); if(!d) return 0;
    sqlite3_stmt *st;
    const char *sql =
        "INSERT INTO BOOK_PROGRESS(BOOK_KEY,MEMBER_PATH,POSITION_MS,UPDATED_AT,COMPLETED) VALUES(?1,?2,?3,?4,?5) "
        "ON CONFLICT(BOOK_KEY) DO UPDATE SET MEMBER_PATH=?2,POSITION_MS=?3,UPDATED_AT=?4,COMPLETED=?5;";
    if(sqlite3_prepare_v2(d, sql, -1, &st, NULL) != SQLITE_OK) return 0;
    sqlite3_bind_text(st, 1, key, -1, SQLITE_STATIC);
    sqlite3_bind_text(st, 2, member_path, -1, SQLITE_STATIC);
    sqlite3_bind_int64(st, 3, position_ms < 0 ? 0 : position_ms);
    sqlite3_bind_int64(st, 4, (sqlite3_int64)time(NULL));
    sqlite3_bind_int(st, 5, completed ? 1 : 0);
    int ok = (sqlite3_step(st) == SQLITE_DONE);
    sqlite3_finalize(st);
    return ok;
}

int mdb_reserved_slot_set(const char *path){
    sqlite3 *d = mdb_core_db(); if(!d || !path || !*path) return 0;
    if(sqlite3_exec(d, "BEGIN IMMEDIATE;", 0, 0, 0) != SQLITE_OK) return 0;
    int ok = 1;
    if(sqlite3_exec(d, "INSERT OR IGNORE INTO CUSTOM_PLAYLIST_INDEX (LIST_ID,LIST_NAME,M3U_PATH) VALUES ("
                       XSTR(DISKOS_RSV_LISTID) ",'diskos-book','');", 0, 0, 0) != SQLITE_OK) ok = 0;
    if(ok && sqlite3_exec(d, "DELETE FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=" XSTR(DISKOS_RSV_LISTID) ";", 0, 0, 0) != SQLITE_OK) ok = 0;
    if(ok){
        sqlite3_stmt *st;
        const char *sql =
            "INSERT INTO CUSTOM_PLAYLIST (PLAYLIST_ID,PATH,NAME,TITLE,ALBUM,ARTIST,GENRE,DURATION,IS_CUE,IS_ISO,IS_DSD,OFFSET) "
            "SELECT " XSTR(DISKOS_RSV_LISTID) ",PATH,NAME,TITLE,ALBUM,ARTIST,GENRE,"
            "(CASE WHEN DURATION>0 THEN DURATION ELSE 86400000 END),0,0,0,0 FROM BOOKS WHERE PATH=?1;";
        if(sqlite3_prepare_v2(d, sql, -1, &st, NULL) == SQLITE_OK){
            sqlite3_bind_text(st, 1, path, -1, SQLITE_STATIC);
            if(sqlite3_step(st) != SQLITE_DONE) ok = 0;
            sqlite3_finalize(st);
        } else ok = 0;
        if(ok && sqlite3_changes(d) == 0){
            sqlite3_stmt *s2;
            if(sqlite3_prepare_v2(d, "INSERT INTO CUSTOM_PLAYLIST (PLAYLIST_ID,PATH,NAME,TITLE,DURATION) VALUES ("
                                     XSTR(DISKOS_RSV_LISTID) ",?1,?1,?1,86400000);", -1, &s2, NULL) == SQLITE_OK){
                sqlite3_bind_text(s2, 1, path, -1, SQLITE_STATIC);
                if(sqlite3_step(s2) != SQLITE_DONE) ok = 0;
                sqlite3_finalize(s2);
            } else ok = 0;
        }
    }
    if(ok && sqlite3_exec(d, "COMMIT;", 0, 0, 0) == SQLITE_OK) return 1;
    sqlite3_exec(d, "ROLLBACK;", 0, 0, 0);
    return 0;
}

int mdb_reserved_slot_set_playlist(long pid){
    sqlite3 *d = mdb_core_db(); if(!d) return 0;
    if(sqlite3_exec(d, "BEGIN IMMEDIATE;", 0, 0, 0) != SQLITE_OK) return 0;
    int ok = 1, n = 0;
    if(sqlite3_exec(d, "INSERT OR IGNORE INTO CUSTOM_PLAYLIST_INDEX (LIST_ID,LIST_NAME,M3U_PATH) VALUES ("
                       XSTR(DISKOS_RSV_LISTID) ",'diskos-book','');", 0, 0, 0) != SQLITE_OK) ok = 0;
    if(ok && sqlite3_exec(d, "DELETE FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=" XSTR(DISKOS_RSV_LISTID) ";", 0, 0, 0) != SQLITE_OK) ok = 0;
    if(ok){
        sqlite3_stmt *st;
        const char *sql = playlist_has_m3u_cols(d) ?
            "INSERT INTO CUSTOM_PLAYLIST (PLAYLIST_ID,PATH,NAME,TITLE,ALBUM,ARTIST,GENRE,DISC,TRACK,IS_CUE,IS_ISO,IS_DSD,OFFSET,DURATION,ALBUM_ARTIST,"
            "IS_M3U,M3U_PATH) "
            "SELECT " XSTR(DISKOS_RSV_LISTID) ",PATH,NAME,TITLE,ALBUM,ARTIST,GENRE,DISC,TRACK,IS_CUE,IS_ISO,IS_DSD,OFFSET,"
            "(CASE WHEN DURATION>0 THEN DURATION ELSE 86400000 END),ALBUM_ARTIST,IFNULL(IS_M3U,0),IFNULL(M3U_PATH,'') "
            "FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=?1 ORDER BY ID;" :
            "INSERT INTO CUSTOM_PLAYLIST (PLAYLIST_ID,PATH,NAME,TITLE,ALBUM,ARTIST,GENRE,DISC,TRACK,IS_CUE,IS_ISO,IS_DSD,OFFSET,DURATION,ALBUM_ARTIST) "
            "SELECT " XSTR(DISKOS_RSV_LISTID) ",PATH,NAME,TITLE,ALBUM,ARTIST,GENRE,DISC,TRACK,IS_CUE,IS_ISO,IS_DSD,OFFSET,"
            "(CASE WHEN DURATION>0 THEN DURATION ELSE 86400000 END),ALBUM_ARTIST "
            "FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=?1 "
            "ORDER BY ID;";
        if(sqlite3_prepare_v2(d, sql, -1, &st, NULL) == SQLITE_OK){
            sqlite3_bind_int64(st, 1, (sqlite3_int64)pid);
            if(sqlite3_step(st) != SQLITE_DONE) ok = 0; else n = sqlite3_changes(d);
            sqlite3_finalize(st);
        } else ok = 0;
    }
    if(ok && n > 0 && sqlite3_exec(d, "COMMIT;", 0, 0, 0) == SQLITE_OK) return n;
    sqlite3_exec(d, "ROLLBACK;", 0, 0, 0);
    return 0;
}
int mdb_reserved_slot_player_pos(long pid, int row){
    sqlite3 *d = mdb_core_db(); if(!d || pid <= 0 || row < 1) return 0;
    sqlite3_stmt *st; char *path = NULL; sqlite3_int64 track = 0; int occ = 0;
    if(sqlite3_prepare_v2(d, "SELECT PATH, IFNULL(TRACK,0), (SELECT COUNT(*) FROM CUSTOM_PLAYLIST c2 WHERE c2.PLAYLIST_ID=?1 "
                             "AND c2.PATH=c.PATH AND IFNULL(c2.TRACK,0)=IFNULL(c.TRACK,0) AND c2.ID<=c.ID) "
                             "FROM CUSTOM_PLAYLIST c WHERE PLAYLIST_ID=?1 ORDER BY ID LIMIT 1 OFFSET ?2;", -1, &st, NULL) != SQLITE_OK) return 0;
    sqlite3_bind_int64(st, 1, pid); sqlite3_bind_int(st, 2, row - 1);
    if(sqlite3_step(st) == SQLITE_ROW && sqlite3_column_text(st, 0)){
        path = strdup((const char *)sqlite3_column_text(st, 0));
        track = sqlite3_column_int64(st, 1); occ = sqlite3_column_int(st, 2);
    }
    sqlite3_finalize(st);
    if(!path || occ < 1){ free(path); return 0; }
    int pos = 0, n = 0, rc = SQLITE_ERROR;
    if(sqlite3_prepare_v2(d, "SELECT PATH,TRACK,IS_CUE,IS_ISO FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=" XSTR(DISKOS_RSV_LISTID) ";",
                          -1, &st, NULL) == SQLITE_OK){
        while((rc = sqlite3_step(st)) == SQLITE_ROW){
            n++;
            const unsigned char *p = sqlite3_column_text(st, 0);
            if(p && !strcmp((const char *)p, path) && sqlite3_column_int64(st, 1) == track && --occ == 0){ pos = n; break; }
        }
        sqlite3_finalize(st);
    }
    free(path);
    return (rc == SQLITE_ROW || rc == SQLITE_DONE) ? pos : 0;
}

int mdb_migrate_books(void){
    sqlite3 *d = mdb_core_db(); if(!d) return 0;
    sqlite3_exec(d, "CREATE TABLE IF NOT EXISTS BOOKS (ID INTEGER PRIMARY KEY autoincrement,"
        "PATH TEXT UNIQUE, NAME TEXT, TITLE TEXT, ARTIST TEXT, ALBUM TEXT, GENRE TEXT,"
        "DURATION BIGINT, ADD_TIME INT8);", 0, 0, 0);
    sqlite3_stmt *c; int have = 0, detect_ok = 0;
    if(sqlite3_prepare_v2(d,
        "SELECT 1 FROM SONG WHERE " MDB_BOOK_SUFFIX " "
        "UNION ALL SELECT 1 FROM MY_LOVE WHERE " MDB_BOOK_SUFFIX " "
        "UNION ALL SELECT 1 FROM CUSTOM_PLAYLIST WHERE " MDB_BOOK_SUFFIX " AND PLAYLIST_ID<>" XSTR(DISKOS_RSV_LISTID)
        " LIMIT 1;", -1, &c, NULL) == SQLITE_OK){
        int rc = sqlite3_step(c);
        if(rc == SQLITE_ROW){ have = 1; detect_ok = 1; }
        else if(rc == SQLITE_DONE){ have = 0; detect_ok = 1; }
        sqlite3_finalize(c);
    }
    if(!detect_ok) return 0;
    if(!have) return 1;
    if(sqlite3_exec(d, "BEGIN IMMEDIATE;", 0, 0, 0) != SQLITE_OK) return 0;
    int ok = sqlite3_exec(d,
        "INSERT OR IGNORE INTO BOOKS(PATH,NAME,TITLE,ARTIST,ALBUM,GENRE,DURATION,ADD_TIME) "
        "SELECT PATH,NAME,TITLE,ARTIST,ALBUM,GENRE,DURATION,ADD_TIME FROM SONG WHERE " MDB_BOOK_SUFFIX ";",0,0,0)==SQLITE_OK
      && sqlite3_exec(d, "DELETE FROM SONG WHERE " MDB_BOOK_SUFFIX ";",0,0,0)==SQLITE_OK
      && sqlite3_exec(d, "CREATE TABLE IF NOT EXISTS DISKOS_BOOK_MOVED(KIND TEXT NOT NULL, LIST_ID INTEGER, PATH TEXT NOT NULL, "
                         "TRACK INTEGER, MOVED_AT INTEGER, UNIQUE(KIND, LIST_ID, PATH, TRACK));",0,0,0)==SQLITE_OK
      && sqlite3_exec(d, "UPDATE OR IGNORE DISKOS_BOOK_MOVED SET LIST_ID=0 WHERE LIST_ID IS NULL;",0,0,0)==SQLITE_OK
      && sqlite3_exec(d, "DELETE FROM DISKOS_BOOK_MOVED WHERE LIST_ID IS NULL;",0,0,0)==SQLITE_OK
      && sqlite3_exec(d, "INSERT OR IGNORE INTO DISKOS_BOOK_MOVED(KIND,LIST_ID,PATH,TRACK,MOVED_AT) "
                         "SELECT 'favourite',0,PATH,IFNULL(TRACK,0),strftime('%s','now') FROM MY_LOVE WHERE " MDB_BOOK_SUFFIX ";",0,0,0)==SQLITE_OK
      && sqlite3_exec(d, "INSERT OR IGNORE INTO DISKOS_BOOK_MOVED(KIND,LIST_ID,PATH,TRACK,MOVED_AT) "
                         "SELECT 'playlist',PLAYLIST_ID,PATH,IFNULL(TRACK,0),strftime('%s','now') FROM CUSTOM_PLAYLIST "
                         "WHERE " MDB_BOOK_SUFFIX " AND PLAYLIST_ID<>" XSTR(DISKOS_RSV_LISTID) ";",0,0,0)==SQLITE_OK
      && sqlite3_exec(d, "DELETE FROM MY_LOVE WHERE " MDB_BOOK_SUFFIX ";",0,0,0)==SQLITE_OK
      && sqlite3_exec(d, "DELETE FROM CUSTOM_PLAYLIST WHERE " MDB_BOOK_SUFFIX " AND PLAYLIST_ID<>" XSTR(DISKOS_RSV_LISTID) ";",0,0,0)==SQLITE_OK;
    if(ok && sqlite3_exec(d, "COMMIT;", 0, 0, 0) == SQLITE_OK) return 1;
    sqlite3_exec(d, "ROLLBACK;", 0, 0, 0);
    return 0;
}

int mdb_unfavorite(int love_id){
    sqlite3 *d = mdb_core_db(); if(!d) return 0;
    sqlite3_stmt *st;
    if(sqlite3_prepare_v2(d, "DELETE FROM MY_LOVE WHERE ID=?1;", -1, &st, NULL) != SQLITE_OK) return 0;
    sqlite3_bind_int(st, 1, love_id);
    int rc = sqlite3_step(st);
    int changed = sqlite3_changes(d);
    sqlite3_finalize(st);
    return rc == SQLITE_DONE && changed > 0;
}

static long book_scope_pid(void){
    sqlite3 *d = mdb_core_db(); if(!d) return 0;
    sqlite3_stmt *st; long pid = 0;
    if(sqlite3_prepare_v2(d, "SELECT ID FROM PLAYLIST_INFO WHERE NAME=? LIMIT 1;", -1, &st, NULL) == SQLITE_OK){
        sqlite3_bind_text(st, 1, MDB_BOOK_SCOPE_NAME, -1, SQLITE_STATIC);
        if(sqlite3_step(st) == SQLITE_ROW) pid = (long)sqlite3_column_int64(st, 0);
        sqlite3_finalize(st);
    }
    if(pid <= 0) pid = mdb_playlist_create(MDB_BOOK_SCOPE_NAME);
    return pid;
}
long mdb_book_scope_set(const char *path){
    if(!path || !path[0]) return 0;
    sqlite3 *d = mdb_core_db(); if(!d) return 0;
    long pid = book_scope_pid();
    if(pid <= 0) return 0;
    int owns_txn;
    if(!mdb_core_sp_begin(d, "bookscope", &owns_txn)) return 0;
    sqlite3_stmt *st;
    int ok = 0;
    if(sqlite3_prepare_v2(d, "DELETE FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=?;", -1, &st, NULL) == SQLITE_OK){
        sqlite3_bind_int64(st, 1, pid); ok = sqlite3_step(st) == SQLITE_DONE; sqlite3_finalize(st);
    }
    if(ok) ok = mdb_playlist_add_song(pid, path) > 0;
    if(ok && mdb_core_sp_commit(d, "bookscope", owns_txn)) return pid;
    mdb_core_sp_abort(d, "bookscope", owns_txn);
    return 0;
}
int mdb_set_peq(int style_preset, double master_gain, const char *params_json){
    sqlite3 *d = mdb_core_db(); if(!d) return 0;
    int owns = 0;
    if(!mdb_core_sp_begin(d, "setpeq", &owns)) return 0;
    sqlite3_stmt *st = NULL;
    int rc = SQLITE_ERROR;
    if(sqlite3_prepare_v2(d, "UPDATE PEQ SET MASTER_GAIN=?, PARAMS_JSON=? WHERE STYLE_PRESET=?;", -1, &st, NULL) == SQLITE_OK){
        sqlite3_bind_double(st, 1, master_gain);
        sqlite3_bind_text(st, 2, params_json?params_json:"", -1, SQLITE_STATIC);
        sqlite3_bind_int(st, 3, style_preset);
        rc = sqlite3_step(st);
        sqlite3_finalize(st);
        st = NULL;
    }
    if(rc == SQLITE_DONE && sqlite3_changes(d) == 0){
        char nm[16] = "Custom";
        if(style_preset >= 11 && style_preset <= 20) snprintf(nm, sizeof nm, "USER%d", style_preset - 10);
        if(sqlite3_prepare_v2(d, "INSERT INTO PEQ (STYLE_NAME, MASTER_GAIN, PARAMS_JSON, STYLE_PRESET) VALUES (?,?,?,?);", -1, &st, NULL) == SQLITE_OK){
            sqlite3_bind_text(st, 1, nm, -1, SQLITE_TRANSIENT);
            sqlite3_bind_double(st, 2, master_gain);
            sqlite3_bind_text(st, 3, params_json?params_json:"", -1, SQLITE_STATIC);
            sqlite3_bind_int(st, 4, style_preset);
            rc = sqlite3_step(st);
            sqlite3_finalize(st);
            st = NULL;
        } else rc = SQLITE_ERROR;
    }
    if(rc == SQLITE_DONE && mdb_core_sp_commit(d, "setpeq", owns)) return 1;
    mdb_core_sp_abort(d, "setpeq", owns);
    return 0;
}
int mdb_get_peq(int style_preset, int *master_out, int *gains_out){
    if(gains_out) for(int i=0;i<10;i++) gains_out[i]=0;
    if(master_out) *master_out=0;
    sqlite3 *d = mdb_core_db(); if(!d) return -1;
    sqlite3_stmt *st;
    if(sqlite3_prepare_v2(d, "SELECT MASTER_GAIN, PARAMS_JSON FROM PEQ WHERE STYLE_PRESET=?;", -1, &st, NULL) != SQLITE_OK) return -1;
    sqlite3_bind_int(st, 1, style_preset);
    int found = 0, rc = sqlite3_step(st);
    if(rc == SQLITE_ROW){
        found = 1;
        if(master_out) *master_out = sqlite3_column_int(st, 0);
        const char *js = (const char*)sqlite3_column_text(st, 1);
        if(gains_out && js){
            int n=0; const char *p=js;
            while(n<10 && (p=strstr(p, "\"gain\"")) != NULL){
                p += 6;
                while(*p==':'||*p==' '||*p=='"') p++;
                int neg=0; if(*p=='-'){ neg=1; p++; }
                int g=0; while(*p>='0'&&*p<='9' && g<100000){ g=g*10+(*p-'0'); p++; }
                gains_out[n++] = neg ? -g : g;
            }
        }
    }
    sqlite3_finalize(st);
    if(!found && rc != SQLITE_DONE) return -1;
    return found;
}

static int peq_tok_int(const char *js, const jsmntok_t *t, long *out){
    const char *p = js + t->start, *end = js + t->end;
    int neg = 0; if(p < end && *p == '-'){ neg = 1; p++; }
    if(p >= end || !(*p>='0'&&*p<='9')) return 0;
    if(*p == '0' && p+1 < end && p[1]>='0'&&p[1]<='9') return 0;
    long v = 0; while(p < end && *p>='0'&&*p<='9'){ if(v > 10000000) return 0; v = v*10 + (*p-'0'); p++; }
    if(p < end && *p == '.'){ p++; if(p >= end || !(*p>='0'&&*p<='9')) return 0;
                              while(p < end && *p>='0'&&*p<='9'){ if(*p != '0') return 0; p++; } }
    if(p != end) return 0;
    *out = neg ? -v : v; return 1;
}
static int peq_key_is(const char *js, const jsmntok_t *t, const char *s){
    int n = t->end - t->start;
    return n == (int)strlen(s) && strncmp(js + t->start, s, (size_t)n) == 0;
}

int mdb_peq_is_graphic(int style_preset){
    static const int GFREQ[10] = {32,64,125,250,500,1000,2000,4000,8000,16000};
    sqlite3 *d = mdb_core_db(); if(!d) return -1;
    sqlite3_stmt *st;
    if(sqlite3_prepare_v2(d, "SELECT MASTER_GAIN, PARAMS_JSON FROM PEQ WHERE STYLE_PRESET=?;", -1, &st, NULL) != SQLITE_OK) return -1;
    sqlite3_bind_int(st, 1, style_preset);
    int rc = sqlite3_step(st), graphic = 1;
    if(rc == SQLITE_ROW){
        const char *ms = (const char*)sqlite3_column_text(st, 0);
        if(ms && ms[0]){
            const char *p = ms; int neg = 0, ok = 1; long mv = 0;
            if(*p == '-'){ neg = 1; p++; }
            if(!(*p>='0'&&*p<='9')) ok = 0;
            while(*p>='0'&&*p<='9'){ mv = (mv < 100000) ? mv*10 + (*p-'0') : 100000; p++; }
            if(*p == '.'){ p++; while(*p>='0'&&*p<='9'){ if(*p != '0') ok = 0; p++; } }
            if(*p) ok = 0;
            if(neg) mv = -mv;
            if(!ok || mv < -12 || mv > 12) graphic = 0;
        }
        const char *js = (const char*)sqlite3_column_text(st, 1);
        int jlen = js ? sqlite3_column_bytes(st, 1) : 0;
        if(graphic && js){
            jsmn_parser jp; jsmntok_t tok[256]; jsmn_init(&jp);
            int nt = jsmn_parse(&jp, js, jlen, tok, (unsigned)(sizeof tok / sizeof tok[0]));
            if(nt < 1 || tok[0].type != JSMN_ARRAY || tok[0].size != 10) graphic = 0;
            else {
                int re = tok[0].end;
                while(re < jlen && (js[re]==' '||js[re]=='\t'||js[re]=='\n'||js[re]=='\r')) re++;
                if(re != jlen) graphic = 0;
                int ti = 1;
                for(int band = 0; graphic && band < 10; band++){
                    if(ti >= nt || tok[ti].type != JSMN_OBJECT){ graphic = 0; break; }
                    int nfields = tok[ti].size; ti++;
                    int have_ft = 0, have_fr = 0, have_q = 0, have_g = 0;
                    for(int f = 0; graphic && f < nfields; f++){
                        if(ti + 1 >= nt || tok[ti].type != JSMN_STRING){ graphic = 0; break; }
                        const jsmntok_t *k = &tok[ti], *val = &tok[ti + 1];
                        if(val->type == JSMN_OBJECT || val->type == JSMN_ARRAY){ graphic = 0; break; }
                        long v;
                        if(peq_key_is(js, k, "filterType")){ if(have_ft || val->type != JSMN_PRIMITIVE || !peq_tok_int(js, val, &v) || v != 0) graphic = 0; else have_ft = 1; }
                        else if(peq_key_is(js, k, "frequency")){ if(have_fr || val->type != JSMN_PRIMITIVE || !peq_tok_int(js, val, &v) || v != GFREQ[band]) graphic = 0; else have_fr = 1; }
                        else if(peq_key_is(js, k, "qValue")){ if(have_q || val->type != JSMN_STRING || !(val->end - val->start == 3 && strncmp(js + val->start, "0.7", 3) == 0)) graphic = 0; else have_q = 1; }
                        else if(peq_key_is(js, k, "gain")){ if(have_g || val->type != JSMN_STRING || !peq_tok_int(js, val, &v) || v < -12 || v > 12) graphic = 0; else have_g = 1; }
                        ti += 2;
                    }
                    if(graphic && !(have_ft && have_fr && have_q && have_g)) graphic = 0;
                }
            }
        }
    }
    sqlite3_finalize(st);
    if(rc != SQLITE_ROW && rc != SQLITE_DONE) return -1;
    return graphic;
}

int mdb_search(const char *q, const mdb_song_t **out, int cap){
    if(!q || !q[0]) return 0;
    int n = 0;
    for(int i=0;i<g_n && n<cap;i++){
        const mdb_song_t *s = &g_songs[i];
        if(strcasestr(s->title, q) || strcasestr(s->artist, q) || strcasestr(s->album, q))
            out[n++] = s;
    }
    return n;
}
static int q_busy(int rc){ rc &= 0xFF; return rc == SQLITE_BUSY || rc == SQLITE_LOCKED; }

int mdb_player_list_count(void){
    sqlite3 *d = mdb_core_qdb(); if(!d) return 0;
    sqlite3_stmt *q = NULL;
    if(sqlite3_prepare_v2(d, "SELECT COUNT(*) FROM LIST_SONG_0;", -1, &q, NULL) != SQLITE_OK){
        if(q) sqlite3_finalize(q);
        return 0;
    }
    int n = 0;
    if(sqlite3_step(q) == SQLITE_ROW) n = sqlite3_column_int(q, 0);
    sqlite3_finalize(q);
    return n > 0 ? n : 0;
}

int mdb_upnext(int shuffle, int cur_pos_id, const char *cur_path, mdb_qrow_t *out, int cap, int *more){
    if(more) *more = 0;
    if(!out || cap < 1) return MDB_UPNEXT_ERROR;
    sqlite3 *d = mdb_core_qdb(); if(!d) return MDB_UPNEXT_ERROR;
    const char *sql = shuffle
        ? "WITH B AS (SELECT ID,ROW_NUMBER() OVER (ORDER BY ID) AS ORD,TITLE,NAME,ARTIST,PATH,DURATION FROM LIST_SONG_0),"
          "C AS (SELECT (SELECT COUNT(*) FROM LIST_SONG_0) AS N0,(SELECT COUNT(*) FROM LIST_SONG_3) AS N3,"
          "(SELECT COUNT(DISTINCT POS_ID) FROM LIST_SONG_3) AS ND,"
          "CASE WHEN ?1>0 THEN ?1 ELSE (SELECT CASE WHEN COUNT(*)=1 THEN MAX(ID) END FROM LIST_SONG_0 WHERE PATH=?2) END AS TID),"
          "X AS (SELECT R.ID AS RID,B.ID AS BID,B.ORD,B.TITLE,B.NAME,B.ARTIST,B.PATH,B.DURATION FROM LIST_SONG_3 R LEFT JOIN B ON B.ID=R.POS_ID) "
          "SELECT C.N0,C.N3,C.ND,C.TID,X.RID,X.BID,X.ORD,X.TITLE,X.NAME,X.ARTIST,X.PATH,X.DURATION FROM C LEFT JOIN X ON 1 ORDER BY X.RID;"
        : "WITH B AS (SELECT ID,ROW_NUMBER() OVER (ORDER BY ID) AS ORD,TITLE,NAME,ARTIST,PATH,DURATION FROM LIST_SONG_0),"
          "C AS (SELECT (SELECT COUNT(*) FROM LIST_SONG_0) AS N0,"
          "CASE WHEN ?1>0 THEN ?1 ELSE (SELECT CASE WHEN COUNT(*)=1 THEN MAX(ID) END FROM LIST_SONG_0 WHERE PATH=?2) END AS TID) "
          "SELECT C.N0,C.N0,C.N0,C.TID,B.ID,B.ID,B.ORD,B.TITLE,B.NAME,B.ARTIST,B.PATH,B.DURATION FROM C LEFT JOIN B ON 1 ORDER BY B.ID;";
    sqlite3_stmt *q = NULL;
    int rc = sqlite3_prepare_v2(d, sql, -1, &q, NULL);
    if(rc != SQLITE_OK){ int b = q_busy(sqlite3_extended_errcode(d)); if(q) sqlite3_finalize(q); return b ? MDB_UPNEXT_BUSY : MDB_UPNEXT_ERROR; }
    sqlite3_bind_int(q, 1, cur_pos_id > 0 ? cur_pos_id : 0);
    if(cur_path && cur_path[0]) sqlite3_bind_text(q, 2, cur_path, -1, SQLITE_TRANSIENT); else sqlite3_bind_null(q, 2);
    int n = 0, found = 0, first = 1, status = 0, have_status = 0, target = 0, extra = 0;
    while((rc = sqlite3_step(q)) == SQLITE_ROW){
        if(first){
            first = 0;
            int n0 = sqlite3_column_int(q, 0), n3 = sqlite3_column_int(q, 1), nd = sqlite3_column_int(q, 2);
            if(sqlite3_column_type(q, 4) == SQLITE_NULL){
                status = n0 == 0 ? MDB_UPNEXT_EMPTY : MDB_UPNEXT_NOTFOUND;
                have_status = 1; break;
            }
            if(n3 != n0 || nd != n0){ status = MDB_UPNEXT_NOTFOUND; have_status = 1; break; }
            if(sqlite3_column_type(q, 3) == SQLITE_NULL){ status = MDB_UPNEXT_NOTFOUND; have_status = 1; break; }
            target = sqlite3_column_int(q, 3);
        }
        if(sqlite3_column_type(q, 5) == SQLITE_NULL){ status = MDB_UPNEXT_NOTFOUND; have_status = 1; break; }
        int id = sqlite3_column_int(q, 5);
        if(!found){ if(id != target) continue; found = 1; }
        if(n >= cap){ extra++; continue; }
        mdb_qrow_t *r = &out[n++];
        memset(r, 0, sizeof *r);
        r->base_id = id;
        r->ord = sqlite3_column_int(q, 6);
        const char *t = (const char *)sqlite3_column_text(q, 7);
        if(!t || !t[0]) t = (const char *)sqlite3_column_text(q, 8);
        const char *p = (const char *)sqlite3_column_text(q, 10);
        if(!t || !t[0]){ const char *sl = p ? strrchr(p, '/') : NULL; t = sl ? sl + 1 : p; }
        snprintf(r->title, sizeof r->title, "%s", t ? t : "");
        const char *ar = (const char *)sqlite3_column_text(q, 9);
        snprintf(r->artist, sizeof r->artist, "%s", ar ? ar : "");
        snprintf(r->path, sizeof r->path, "%s", p ? p : "");
        sqlite3_int64 dm = sqlite3_column_int64(q, 11);
        r->dur_ms = (dm > 0 && dm <= 2147483647) ? (int)dm : 0;
    }
    int busy = (rc != SQLITE_ROW && rc != SQLITE_DONE) && q_busy(sqlite3_extended_errcode(d));
    sqlite3_finalize(q);
    if(have_status) return status;
    if(rc != SQLITE_DONE) return busy ? MDB_UPNEXT_BUSY : MDB_UPNEXT_ERROR;
    if(first) return MDB_UPNEXT_ERROR;
    if(!found) return MDB_UPNEXT_NOTFOUND;
    if(more) *more = extra;
    return n;
}

int mdb_queue_row_valid(int base_id, int ord, const char *path){
    sqlite3 *d = mdb_core_qdb(); if(!d || !path) return -1;
    sqlite3_stmt *q = NULL;
    if(sqlite3_prepare_v2(d, "SELECT (SELECT COUNT(*) FROM LIST_SONG_0 r WHERE r.ID<=s.ID),s.PATH FROM LIST_SONG_0 s WHERE s.ID=?1;",
                             -1, &q, NULL) != SQLITE_OK){ if(q) sqlite3_finalize(q); return -1; }
    sqlite3_bind_int(q, 1, base_id);
    int v, rc = sqlite3_step(q);
    if(rc == SQLITE_ROW){
        const char *p = (const char *)sqlite3_column_text(q, 1);
        v = sqlite3_column_int(q, 0) == ord && p && !strcmp(p, path);
    } else v = rc == SQLITE_DONE ? 0 : -1;
    sqlite3_finalize(q);
    return v;
}
