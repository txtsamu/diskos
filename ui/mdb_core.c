/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#include "mdb_core.h"
#include "sdio.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <pthread.h>

#define MDB_CORE_DEFAULT_PATH "/usr/data/fiio/db/song.db"
#define MDB_CORE_PATH_MAX 512

static char g_path[MDB_CORE_PATH_MAX] = MDB_CORE_DEFAULT_PATH;

int mdb_core_table_has_col(sqlite3 *d, const char *table, const char *col){
    char q[96]; snprintf(q, sizeof q, "PRAGMA table_info(%s);", table);
    sqlite3_stmt *st; int has = 0;
    if(sqlite3_prepare_v2(d, q, -1, &st, NULL) != SQLITE_OK) return 0;
    while(!has && sqlite3_step(st) == SQLITE_ROW){ const unsigned char *n = sqlite3_column_text(st, 1); has = n && !strcasecmp((const char *)n, col); }
    sqlite3_finalize(st);
    return has;
}

static void db_indexes(sqlite3 *d){
    sqlite3_exec(d, "CREATE INDEX IF NOT EXISTS diskos_song_path ON SONG(PATH);", 0, 0, 0);
    sqlite3_exec(d, "CREATE INDEX IF NOT EXISTS diskos_song_album ON SONG(ALBUM);", 0, 0, 0);
    sqlite3_exec(d, "CREATE INDEX IF NOT EXISTS diskos_song_artist ON SONG(ARTIST);", 0, 0, 0);
    if(mdb_core_table_has_col(d, "SONG", "ALBUM_ARTIST"))
        sqlite3_exec(d, "CREATE INDEX IF NOT EXISTS diskos_song_album_artist ON SONG(ALBUM_ARTIST);", 0, 0, 0);
    sqlite3_exec(d, "CREATE INDEX IF NOT EXISTS diskos_song_genre ON SONG(GENRE);", 0, 0, 0);
    sqlite3_exec(d, "CREATE INDEX IF NOT EXISTS diskos_cpl_pid ON CUSTOM_PLAYLIST(PLAYLIST_ID);", 0, 0, 0);
    sqlite3_exec(d, "CREATE INDEX IF NOT EXISTS diskos_cpl_pid_path ON CUSTOM_PLAYLIST(PLAYLIST_ID,PATH);", 0, 0, 0);
    sqlite3_exec(d, "CREATE INDEX IF NOT EXISTS diskos_plays_last ON PLAY_STATS(LAST_PLAYED);", 0, 0, 0);
    sqlite3_exec(d, "CREATE INDEX IF NOT EXISTS diskos_plays_plays_last ON PLAY_STATS(PLAYS,LAST_PLAYED);", 0, 0, 0);
    if(mdb_core_table_has_col(d, "PLAYLIST_INFO", "NAME"))
        sqlite3_exec(d, "CREATE INDEX IF NOT EXISTS diskos_pli_name ON PLAYLIST_INFO(NAME);", 0, 0, 0);
}

static sqlite3 *g_db;
static pthread_mutex_t g_db_mu = PTHREAD_MUTEX_INITIALIZER;

sqlite3 *mdb_core_db(void){
    pthread_mutex_lock(&g_db_mu);
    if(!g_db){
        sqlite3 *tmp = NULL;
        if(sqlite3_open_v2(g_path, &tmp, SQLITE_OPEN_READWRITE|SQLITE_OPEN_FULLMUTEX, NULL) == SQLITE_OK){
            sqlite3_busy_timeout(tmp, 1000);
            sqlite3_exec(tmp, "PRAGMA journal_mode=WAL;", 0, 0, 0);
            if(!mdb_core_table_has_col(tmp, "SONG", "ACCENT"))
                sqlite3_exec(tmp, "ALTER TABLE SONG ADD COLUMN ACCENT INTEGER DEFAULT 0;", 0, 0, 0);
            if(!mdb_core_table_has_col(tmp, "SONG", "ACCENT_KEY"))
                sqlite3_exec(tmp, "ALTER TABLE SONG ADD COLUMN ACCENT_KEY TEXT;", 0, 0, 0);
            int ok = sqlite3_exec(tmp, "CREATE TABLE IF NOT EXISTS PLAY_STATS(PATH TEXT PRIMARY KEY, "
                                       "PLAYS INTEGER DEFAULT 0, LAST_PLAYED INTEGER DEFAULT 0);", 0, 0, 0) == SQLITE_OK
                  && sqlite3_exec(tmp, "CREATE TABLE IF NOT EXISTS BOOK_PROGRESS(BOOK_KEY TEXT PRIMARY KEY, "
                                       "MEMBER_PATH TEXT NOT NULL, POSITION_MS INTEGER NOT NULL DEFAULT 0, "
                                       "UPDATED_AT INTEGER NOT NULL DEFAULT 0, COMPLETED INTEGER NOT NULL DEFAULT 0);", 0, 0, 0) == SQLITE_OK
                  && sqlite3_exec(tmp, "CREATE TABLE IF NOT EXISTS DISKOS_META(K TEXT PRIMARY KEY, V INTEGER NOT NULL);", 0, 0, 0) == SQLITE_OK
                  && sqlite3_exec(tmp, "CREATE TABLE IF NOT EXISTS DISKOS_PL_EXPORT(PID INTEGER PRIMARY KEY, UID INTEGER NOT NULL);", 0, 0, 0) == SQLITE_OK;
            if(ok) db_indexes(tmp);
            if(ok) g_db = tmp; else sqlite3_close(tmp);
        } else if(tmp){ sqlite3_close(tmp); }
    }
    sqlite3 *ret = g_db;
    pthread_mutex_unlock(&g_db_mu);
    return ret;
}

sqlite3 *mdb_core_db_raw(void){
    pthread_mutex_lock(&g_db_mu);
    sqlite3 *ret = g_db;
    pthread_mutex_unlock(&g_db_mu);
    return ret;
}

static sqlite3 *g_db_ro;
static pthread_mutex_t g_db_ro_mu = PTHREAD_MUTEX_INITIALIZER;

sqlite3 *mdb_core_db_ro(void){
    mdb_core_db();
    pthread_mutex_lock(&g_db_ro_mu);
    if(!g_db_ro){
        sqlite3 *tmp = NULL;
        if(sqlite3_open_v2(g_path, &tmp, SQLITE_OPEN_READONLY|SQLITE_OPEN_FULLMUTEX, NULL) == SQLITE_OK){
            sqlite3_busy_timeout(tmp, 1000);
            g_db_ro = tmp;
        } else if(tmp){ sqlite3_close(tmp); }
    }
    sqlite3 *ret = g_db_ro;
    pthread_mutex_unlock(&g_db_ro_mu);
    return ret;
}

static sqlite3 *g_db_w;
static pthread_mutex_t g_db_w_mu = PTHREAD_MUTEX_INITIALIZER;

sqlite3 *mdb_core_db_w(void){
    mdb_core_db();
    pthread_mutex_lock(&g_db_w_mu);
    if(!g_db_w){
        sqlite3 *tmp = NULL;
        if(sqlite3_open_v2(g_path, &tmp, SQLITE_OPEN_READWRITE|SQLITE_OPEN_FULLMUTEX, NULL) == SQLITE_OK){
            sqlite3_busy_timeout(tmp, 500);
            g_db_w = tmp;
        } else if(tmp){ sqlite3_close(tmp); }
    }
    sqlite3 *ret = g_db_w;
    pthread_mutex_unlock(&g_db_w_mu);
    return ret;
}

void mdb_core_db_w_lock(void){ pthread_mutex_lock(&g_db_w_mu); }
void mdb_core_db_w_unlock(void){ pthread_mutex_unlock(&g_db_w_mu); }

static sqlite3 *g_qdb;

sqlite3 *mdb_core_qdb(void){
    if(!g_qdb){
        sqlite3 *tmp = NULL;
        if(sqlite3_open_v2(g_path, &tmp, SQLITE_OPEN_READONLY, NULL) == SQLITE_OK){
            sqlite3_busy_timeout(tmp, 200);
            g_qdb = tmp;
        } else if(tmp) sqlite3_close(tmp);
    }
    return g_qdb;
}

int mdb_core_set_path(const char *path){
    if(!path || !path[0]) return 0;
    if(g_db || g_db_ro || g_db_w || g_qdb) return 0;
    snprintf(g_path, sizeof g_path, "%s", path);
    return 1;
}

const char *mdb_core_path(void){ return g_path; }

void mdb_core_close(void){
    pthread_mutex_lock(&g_db_mu);
    if(g_db){ sqlite3_close(g_db); g_db = NULL; }
    pthread_mutex_unlock(&g_db_mu);
    pthread_mutex_lock(&g_db_ro_mu);
    if(g_db_ro){ sqlite3_close(g_db_ro); g_db_ro = NULL; }
    pthread_mutex_unlock(&g_db_ro_mu);
    pthread_mutex_lock(&g_db_w_mu);
    if(g_db_w){ sqlite3_close(g_db_w); g_db_w = NULL; }
    pthread_mutex_unlock(&g_db_w_mu);
    if(g_qdb){ sqlite3_close(g_qdb); g_qdb = NULL; }
}

int mdb_core_sp_begin(sqlite3 *d, const char *name, int *owns){
    *owns = sqlite3_get_autocommit(d);
    if(*owns && sqlite3_exec(d, "BEGIN IMMEDIATE;", 0, 0, 0) != SQLITE_OK) return 0;
    char q[64]; snprintf(q, sizeof q, "SAVEPOINT %s;", name);
    if(sqlite3_exec(d, q, 0, 0, 0) != SQLITE_OK){
        if(*owns) sqlite3_exec(d, "ROLLBACK;", 0, 0, 0);
        return 0;
    }
    return 1;
}

int mdb_core_sp_commit(sqlite3 *d, const char *name, int owns){
    char q[64]; snprintf(q, sizeof q, "RELEASE %s;", name);
    int ok = sqlite3_exec(d, q, 0, 0, 0) == SQLITE_OK;
    if(owns){
        if(ok) ok = sqlite3_exec(d, "COMMIT;", 0, 0, 0) == SQLITE_OK;
        if(!ok && !sqlite3_get_autocommit(d)) sqlite3_exec(d, "ROLLBACK;", 0, 0, 0);
    }
    return ok;
}

void mdb_core_sp_abort(sqlite3 *d, const char *name, int owns){
    char q[64]; snprintf(q, sizeof q, "ROLLBACK TO %s;", name);
    sqlite3_exec(d, q, 0, 0, 0);
    snprintf(q, sizeof q, "RELEASE %s;", name);
    sqlite3_exec(d, q, 0, 0, 0);
    if(owns && !sqlite3_get_autocommit(d)) sqlite3_exec(d, "ROLLBACK;", 0, 0, 0);
}

int mdb_core_sd_begin(void){ return sd_io_begin(); }
void mdb_core_sd_end(void){ sd_io_end(); }
int mdb_core_sd_write_begin(void){ return sd_write_begin(); }
void mdb_core_sd_write_end(void){ sd_write_end(); }
