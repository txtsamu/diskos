/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#include "playlistdb.h"
#include "sqlite3.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>

static void trim(char *s){
    char *p = s; while(*p==' '||*p=='\t') p++;
    if(p!=s) memmove(s, p, strlen(p)+1);
    int n = (int)strlen(s);
    while(n>0 && (s[n-1]==' '||s[n-1]=='\t'||s[n-1]=='\r'||s[n-1]=='\n')) s[--n]=0;
}

static const char *colt(sqlite3_stmt *st, int i){
    const char *t = (const char*)sqlite3_column_text(st, i);
    return t ? t : "";
}

#define PL_COLS "PLAYLIST_ID,PATH,NAME,TITLE,ALBUM,ARTIST,GENRE,DISC,TRACK,IS_CUE,IS_ISO,IS_DSD,OFFSET,DURATION,NAME_CODE,TITLE_CODE,ALBUM_CODE,ARTIST_CODE,GENRE_CODE,ADD_TIME,SAMPLE_RATE,BIT_PER_SAMPLE,CHANNELS,BIT_RATE,SONG_MIMETYPE,SONG_PRODUCTION_YEAR,IS_SELECT,ALBUM_ARTIST,ALBUM_ARTIST_CODE"
#define PL_SRC  "PATH,NAME,TITLE,ALBUM,ARTIST,GENRE,DISC,TRACK,IS_CUE,IS_ISO,IS_DSD,OFFSET,DURATION,NAME_CODE,TITLE_CODE,ALBUM_CODE,ARTIST_CODE,GENRE_CODE,ADD_TIME,SAMPLE_RATE,BIT_PER_SAMPLE,CHANNELS,BIT_RATE,SONG_MIMETYPE,SONG_PRODUCTION_YEAR,IS_SELECT,ALBUM_ARTIST,ALBUM_ARTIST_CODE"

#define PL_NODUP "AND NOT EXISTS (SELECT 1 FROM CUSTOM_PLAYLIST c WHERE c.PLAYLIST_ID=?1 AND c.PATH=S.PATH AND IFNULL(c.TRACK,0)=IFNULL(S.TRACK,0))"
#define PL_ADD_SONG_SQL "INSERT OR IGNORE INTO CUSTOM_PLAYLIST (" PL_COLS ") " \
                        "SELECT ?1," PL_SRC " FROM SONG S WHERE S.PATH=?2 " PL_NODUP " GROUP BY S.PATH,IFNULL(S.TRACK,0) ORDER BY MIN(S.ID);"
#define PL_ADD_SUBTRACK_SQL "INSERT OR IGNORE INTO CUSTOM_PLAYLIST (" PL_COLS ") " \
                            "SELECT ?1," PL_SRC " FROM SONG S WHERE S.PATH=?2 AND IFNULL(S.TRACK,0)=?3 " \
                            "AND (IFNULL(S.IS_CUE,0)<>0 OR IFNULL(S.IS_ISO,0)<>0) " PL_NODUP " ORDER BY S.ID LIMIT 1;"
#define M3U_TRACK_TAG "#DISKOS-TRACK:"

static sqlite3_int64 mdb_scalar_i64(sqlite3 *d, const char *sql, int *ok){
    sqlite3_stmt *st; sqlite3_int64 v = 0; *ok = 0;
    if(sqlite3_prepare_v2(d, sql, -1, &st, NULL) != SQLITE_OK) return 0;
    if(sqlite3_step(st) == SQLITE_ROW){ v = sqlite3_column_int64(st, 0); *ok = 1; }
    sqlite3_finalize(st);
    return v;
}

static long long diskos_next_export_uid(sqlite3 *d){
    static int tables_ok;
    if(!tables_ok){
        if(sqlite3_exec(d, "CREATE TABLE IF NOT EXISTS DISKOS_META(K TEXT PRIMARY KEY, V INTEGER NOT NULL);", 0, 0, 0) != SQLITE_OK) return 0;
        if(sqlite3_exec(d, "CREATE TABLE IF NOT EXISTS DISKOS_PL_EXPORT(PID INTEGER PRIMARY KEY, UID INTEGER NOT NULL);", 0, 0, 0) != SQLITE_OK) return 0;
        tables_ok = 1;
    }
    int ok = 0;
    sqlite3_int64 next = mdb_scalar_i64(d,
        "SELECT COALESCE((SELECT V FROM DISKOS_META WHERE K='pl_export_seq'),1);", &ok);
    if(!ok || next < 1 || next >= 0x7fffffffffffffffLL) return 0;
    char sql[96];
    snprintf(sql, sizeof sql, "INSERT OR REPLACE INTO DISKOS_META(K,V) VALUES('pl_export_seq',%lld);", (long long)next + 1);
    if(sqlite3_exec(d, sql, 0, 0, 0) != SQLITE_OK) return 0;
    return (long long)next;
}
static int diskos_assign_export_uid_val(sqlite3 *d, sqlite3_int64 pid, long long uid){
    if(uid <= 0) return 0;
    sqlite3_stmt *st;
    if(sqlite3_prepare_v2(d, "INSERT OR REPLACE INTO DISKOS_PL_EXPORT(PID,UID) VALUES(?,?);", -1, &st, NULL) != SQLITE_OK) return 0;
    sqlite3_bind_int64(st, 1, pid);
    sqlite3_bind_int64(st, 2, (sqlite3_int64)uid);
    int rc = sqlite3_step(st); sqlite3_finalize(st);
    return rc == SQLITE_DONE;
}
static int diskos_assign_export_uid(sqlite3 *d, sqlite3_int64 pid){
    return diskos_assign_export_uid_val(d, pid, diskos_next_export_uid(d));
}

static int stock_index_present(sqlite3 *d){
    int ok; sqlite3_int64 n = mdb_scalar_i64(d,
        "SELECT COUNT(*) FROM sqlite_master WHERE type='table' AND name='CUSTOM_PLAYLIST_INDEX' COLLATE NOCASE;", &ok);
    return ok && n > 0;
}
static int hidden_playlist_name(const char *name){ return name && name[0] == 0x01; }
static void utf8_clip(char *s){
    size_t n = strlen(s), i = n;
    while(i > 0 && ((unsigned char)s[i-1] & 0xC0) == 0x80) i--;
    if(i == 0) return;
    unsigned char lead = (unsigned char)s[i-1];
    size_t need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
    if(lead >= 0xC0 && n - (i - 1) < need) s[i-1] = 0;
}
static int stock_index_put(sqlite3 *d, sqlite3_int64 pid, const char *name){
    if(pid <= 0 || hidden_playlist_name(name) || !stock_index_present(d)) return 1;
    sqlite3_stmt *st; int ok = 0, changed = 0;
    if(sqlite3_prepare_v2(d, "UPDATE CUSTOM_PLAYLIST_INDEX SET LIST_NAME=?2 WHERE LIST_ID=?1;", -1, &st, NULL) == SQLITE_OK){
        sqlite3_bind_int64(st, 1, pid);
        sqlite3_bind_text(st, 2, name ? name : "", -1, SQLITE_STATIC);
        ok = sqlite3_step(st) == SQLITE_DONE; changed = sqlite3_changes(d);
        sqlite3_finalize(st);
    }
    if(ok && changed == 0){
        ok = 0;
        if(sqlite3_prepare_v2(d, "INSERT INTO CUSTOM_PLAYLIST_INDEX (LIST_ID,LIST_NAME) VALUES (?1,?2);", -1, &st, NULL) == SQLITE_OK){
            sqlite3_bind_int64(st, 1, pid);
            sqlite3_bind_text(st, 2, name ? name : "", -1, SQLITE_STATIC);
            ok = sqlite3_step(st) == SQLITE_DONE;
            sqlite3_finalize(st);
        }
    }
    if(ok){
        char q[200];
        snprintf(q, sizeof q, "INSERT OR REPLACE INTO DISKOS_PL_SYNCED(PID, MEMBERS) VALUES(%lld, "
                              "(SELECT COUNT(*) FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=%lld));", (long long)pid, (long long)pid);
        ok = sqlite3_exec(d, "CREATE TABLE IF NOT EXISTS DISKOS_PL_SYNCED(PID INTEGER PRIMARY KEY, MEMBERS INTEGER NOT NULL DEFAULT 0);",
                          0, 0, 0) == SQLITE_OK;
        if(ok) sqlite3_exec(d, "ALTER TABLE DISKOS_PL_SYNCED ADD COLUMN MEMBERS INTEGER NOT NULL DEFAULT 0;", 0, 0, 0);
        ok = ok && sqlite3_exec(d, q, 0, 0, 0) == SQLITE_OK;
    }
    return ok;
}
static int stock_index_drop(sqlite3 *d, sqlite3_int64 pid){
    if(pid <= 0 || !stock_index_present(d)) return 1;
    sqlite3_stmt *st; int ok = 0;
    if(sqlite3_prepare_v2(d, "DELETE FROM CUSTOM_PLAYLIST_INDEX WHERE LIST_ID=?1;", -1, &st, NULL) == SQLITE_OK){
        sqlite3_bind_int64(st, 1, pid); ok = sqlite3_step(st) == SQLITE_DONE; sqlite3_finalize(st);
    }
    return ok;
}
int mdb_playlist_sync_registry(void){
    sqlite3 *d = mdb_core_db(); if(!d) return 0;
    if(!stock_index_present(d)) return 1;
    sqlite3_exec(d, "CREATE TABLE IF NOT EXISTS PLAYLIST_INFO (ID INTEGER PRIMARY KEY AUTOINCREMENT, NAME TEXT, ADD_TIME INT8);", 0, 0, 0);
    int owns_txn;
    if(!mdb_core_sp_begin(d, "plsync", &owns_txn)) return 0;
    int ok = 1;
    if(sqlite3_exec(d, "CREATE TABLE IF NOT EXISTS DISKOS_PL_SYNCED(PID INTEGER PRIMARY KEY, MEMBERS INTEGER NOT NULL DEFAULT 0);",
                    0, 0, 0) != SQLITE_OK) ok = 0;
    sqlite3_exec(d, "ALTER TABLE DISKOS_PL_SYNCED ADD COLUMN MEMBERS INTEGER NOT NULL DEFAULT 0;", 0, 0, 0);
    const char *gone = "FROM DISKOS_PL_SYNCED y WHERE y.MEMBERS>0 "
        "AND NOT EXISTS (SELECT 1 FROM CUSTOM_PLAYLIST_INDEX i WHERE i.LIST_ID=y.PID) "
        "AND NOT EXISTS (SELECT 1 FROM CUSTOM_PLAYLIST m WHERE m.PLAYLIST_ID=y.PID)";
    char q[600];
    snprintf(q, sizeof q, "DELETE FROM PLAYLIST_INFO WHERE ID IN (SELECT PID %s);", gone);
    if(ok && sqlite3_exec(d, q, 0, 0, 0) != SQLITE_OK) ok = 0;
    snprintf(q, sizeof q, "DELETE FROM DISKOS_PL_SYNCED WHERE PID IN (SELECT PID %s);", gone);
    if(ok && sqlite3_exec(d, q, 0, 0, 0) != SQLITE_OK) ok = 0;
    if(ok && sqlite3_exec(d,
        "INSERT INTO CUSTOM_PLAYLIST_INDEX (LIST_ID,LIST_NAME) "
        "SELECT m.PLAYLIST_ID, IFNULL((SELECT NAME FROM PLAYLIST_INFO p WHERE p.ID=m.PLAYLIST_ID AND substr(p.NAME,1,1)<>char(1)), "
        "'custom list '||m.PLAYLIST_ID) FROM (SELECT DISTINCT PLAYLIST_ID FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID>0) m "
        "WHERE NOT EXISTS (SELECT 1 FROM CUSTOM_PLAYLIST_INDEX i WHERE i.LIST_ID=m.PLAYLIST_ID) "
        "AND NOT EXISTS (SELECT 1 FROM PLAYLIST_INFO p WHERE p.ID=m.PLAYLIST_ID AND substr(p.NAME,1,1)=char(1));", 0, 0, 0) != SQLITE_OK) ok = 0;
    sqlite3_stmt *sel = NULL, *ins = NULL;
    if(ok && sqlite3_prepare_v2(d, "SELECT LIST_ID, IFNULL(LIST_NAME,'') FROM CUSTOM_PLAYLIST_INDEX i WHERE LIST_ID>0 "
                                  "AND NOT EXISTS (SELECT 1 FROM PLAYLIST_INFO p WHERE p.ID=i.LIST_ID) ORDER BY LIST_ID;",
                               -1, &sel, NULL) != SQLITE_OK) ok = 0;
    if(ok && sqlite3_prepare_v2(d, "INSERT INTO PLAYLIST_INFO (ID,NAME,ADD_TIME) VALUES (?1,?2,strftime('%s','now'));",
                               -1, &ins, NULL) != SQLITE_OK) ok = 0;
    int rc = ok ? SQLITE_DONE : SQLITE_ERROR;
    while(ok && (rc = sqlite3_step(sel)) == SQLITE_ROW){
        sqlite3_int64 id = sqlite3_column_int64(sel, 0);
        char nm[MDB_STR]; snprintf(nm, sizeof nm, "%s", colt(sel, 1)); utf8_clip(nm); trim(nm);
        if(!nm[0] || hidden_playlist_name(nm)) snprintf(nm, sizeof nm, "custom list %lld", (long long)id);
        sqlite3_reset(ins);
        sqlite3_bind_int64(ins, 1, id); sqlite3_bind_text(ins, 2, nm, -1, SQLITE_TRANSIENT);
        if(sqlite3_step(ins) != SQLITE_DONE) ok = 0;
        if(ok && !diskos_assign_export_uid(d, id)) ok = 0;
    }
    if(ok && rc != SQLITE_DONE) ok = 0;
    if(sel) sqlite3_finalize(sel);
    if(ins) sqlite3_finalize(ins);
    if(ok && sqlite3_exec(d,
        "INSERT INTO CUSTOM_PLAYLIST_INDEX (LIST_ID,LIST_NAME) "
        "SELECT ID, NAME FROM PLAYLIST_INFO p WHERE ID>0 AND substr(NAME,1,1)<>char(1) "
        "AND NOT EXISTS (SELECT 1 FROM CUSTOM_PLAYLIST_INDEX i WHERE i.LIST_ID=p.ID);", 0, 0, 0) != SQLITE_OK) ok = 0;
    if(ok && sqlite3_exec(d,
        "UPDATE CUSTOM_PLAYLIST_INDEX SET LIST_NAME=(SELECT NAME FROM PLAYLIST_INFO p WHERE p.ID=LIST_ID) "
        "WHERE LIST_ID>0 AND LIST_NAME='custom list '||LIST_ID AND EXISTS (SELECT 1 FROM PLAYLIST_INFO p "
        "WHERE p.ID=LIST_ID AND p.NAME<>LIST_NAME AND substr(p.NAME,1,1)<>char(1));", 0, 0, 0) != SQLITE_OK) ok = 0;
    if(ok && sqlite3_exec(d, "INSERT OR REPLACE INTO DISKOS_PL_SYNCED(PID, MEMBERS) "
                             "SELECT c.ID,c.MEMBERS FROM (SELECT p.ID,COUNT(m.PLAYLIST_ID) AS MEMBERS "
                             "FROM PLAYLIST_INFO p LEFT JOIN CUSTOM_PLAYLIST m ON m.PLAYLIST_ID=p.ID "
                             "WHERE p.ID>0 AND EXISTS (SELECT 1 FROM CUSTOM_PLAYLIST_INDEX i WHERE i.LIST_ID=p.ID) "
                             "GROUP BY p.ID) c WHERE NOT EXISTS (SELECT 1 FROM DISKOS_PL_SYNCED y "
                             "WHERE y.PID=c.ID AND y.MEMBERS=c.MEMBERS);", 0, 0, 0) != SQLITE_OK) ok = 0;
    if(ok && mdb_core_sp_commit(d, "plsync", owns_txn)) return 2;
    mdb_core_sp_abort(d, "plsync", owns_txn);
    return 0;
}

static long playlist_create_on(sqlite3 *d, const char *name){
    if(!d) return 0;
    char nm[MDB_STR]; snprintf(nm, sizeof nm, "%s", name ? name : ""); trim(nm); name = nm;
    sqlite3_exec(d, "CREATE TABLE IF NOT EXISTS PLAYLIST_INFO "
                    "(ID INTEGER PRIMARY KEY AUTOINCREMENT, NAME TEXT, ADD_TIME INT8);", 0, 0, 0);
    int owns_txn;
    if(!mdb_core_sp_begin(d, "plcreate", &owns_txn)) return 0;
    sqlite3_stmt *st;
    sqlite3_int64 id = 0;
    int ok = 1;

    if(sqlite3_prepare_v2(d, "INSERT INTO PLAYLIST_INFO (NAME,ADD_TIME) VALUES (?, strftime('%s','now'));",
                          -1, &st, NULL) == SQLITE_OK){
        if(sqlite3_bind_text(st, 1, name?name:"", -1, SQLITE_STATIC) != SQLITE_OK) ok = 0;
        else if(sqlite3_step(st) != SQLITE_DONE) ok = 0;
        sqlite3_finalize(st);
    } else ok = 0;

    if(ok){
        id = sqlite3_last_insert_rowid(d);
        int q;
        sqlite3_int64 hi = mdb_scalar_i64(d, "SELECT COALESCE(MAX(PLAYLIST_ID),0) FROM CUSTOM_PLAYLIST;", &q);
        if(!q) ok = 0;
        if(ok){
            char qs[96]; snprintf(qs, sizeof qs, "SELECT COALESCE(MAX(ID),0) FROM PLAYLIST_INFO WHERE ID<>%lld;", (long long)id);
            sqlite3_int64 v = mdb_scalar_i64(d, qs, &q);
            if(!q) ok = 0; else if(v > hi) hi = v;
        }
        if(ok){
            int has;
            sqlite3_int64 t = mdb_scalar_i64(d,
                "SELECT COUNT(*) FROM sqlite_master WHERE type='table' AND name='CUSTOM_PLAYLIST_INDEX' COLLATE NOCASE;", &has);
            if(!has) ok = 0;
            else if(t > 0){
                int q2; sqlite3_int64 v = mdb_scalar_i64(d, "SELECT COALESCE(MAX(LIST_ID),0) FROM CUSTOM_PLAYLIST_INDEX;", &q2);
                if(!q2) ok = 0; else if(v > hi) hi = v;
            }
        }
        if(ok && id <= hi){
            if(hi >= 0x7fffffffffffffffLL) ok = 0;
            else {
                sqlite3_int64 safe = hi + 1;
                if(sqlite3_prepare_v2(d, "UPDATE PLAYLIST_INFO SET ID=? WHERE ID=?;", -1, &st, NULL) == SQLITE_OK){
                    sqlite3_bind_int64(st, 1, safe); sqlite3_bind_int64(st, 2, id);
                    if(sqlite3_step(st) != SQLITE_DONE || sqlite3_changes(d) != 1) ok = 0;
                    sqlite3_finalize(st);
                } else ok = 0;
                if(ok) id = safe;
            }
        }
        if(ok && id > 0x7fffffffLL) ok = 0;
        if(ok && !diskos_assign_export_uid(d, id)) ok = 0;
        if(ok && !stock_index_put(d, id, name)) ok = 0;
    }

    if(ok && mdb_core_sp_commit(d, "plcreate", owns_txn)) return (long)id;
    mdb_core_sp_abort(d, "plcreate", owns_txn);
    return 0;
}
long mdb_playlist_create(const char *name){
    return playlist_create_on(mdb_core_db(), name);
}
static int pl_insert_step(sqlite3_stmt *st, long pid, const char *path, int track, int has_track){
    if(sqlite3_reset(st) != SQLITE_OK) return 0;
    if(sqlite3_bind_int64(st, 1, pid) != SQLITE_OK) return 0;
    if(sqlite3_bind_text(st, 2, path, -1, SQLITE_STATIC) != SQLITE_OK) return 0;
    if(has_track && sqlite3_bind_int(st, 3, track) != SQLITE_OK) return 0;
    return sqlite3_step(st) == SQLITE_DONE;
}
int mdb_playlist_add_song_ex(long pid, const char *path, int *hard_err){
    if(hard_err) *hard_err = 0;
    if(pid<=0 || !path || !path[0]) return 0;
    sqlite3 *d = mdb_core_db(); if(!d){ if(hard_err) *hard_err = 1; return 0; }
    sqlite3_stmt *st;
    if(sqlite3_prepare_v2(d, PL_ADD_SONG_SQL, -1, &st, NULL) != SQLITE_OK){ if(hard_err) *hard_err = 1; return 0; }
    int ok = pl_insert_step(st, pid, path, 0, 0);
    sqlite3_finalize(st);
    if(!ok){ if(hard_err) *hard_err = 1; return 0; }
    return (sqlite3_changes(d) > 0) ? 1 : 0;
}
int mdb_playlist_add_song(long pid, const char *path){
    return mdb_playlist_add_song_ex(pid, path, NULL);
}
static int song_subtrack_core(const char *path, int pos_id, const char *title, int need_title, int *track, int *is_cue, int *is_iso){
    if(!path || !path[0] || pos_id <= 0) return 0;
    if(need_title && (!title || !title[0])) return 0;
    sqlite3 *d = mdb_core_db(); if(!d) return 0;
    sqlite3_stmt *st; int r = 0;
    if(sqlite3_prepare_v2(d, "SELECT IFNULL(TRACK,0),IFNULL(IS_CUE,0),IFNULL(IS_ISO,0) FROM LIST_SONG_0 WHERE ID=?1 AND PATH=?2 "
                          "AND (?4=0 OR TITLE=?3 OR NAME=?3);",
                          -1, &st, NULL) != SQLITE_OK) return 0;
    sqlite3_bind_int(st, 1, pos_id); sqlite3_bind_text(st, 2, path, -1, SQLITE_STATIC);
    sqlite3_bind_text(st, 3, title ? title : "", -1, SQLITE_STATIC); sqlite3_bind_int(st, 4, need_title ? 1 : 0);
    if(sqlite3_step(st) == SQLITE_ROW && (sqlite3_column_int(st, 1) || sqlite3_column_int(st, 2))){
        if(track) *track = sqlite3_column_int(st, 0);
        if(is_cue) *is_cue = sqlite3_column_int(st, 1) != 0;
        if(is_iso) *is_iso = sqlite3_column_int(st, 2) != 0;
        r = 1;
    }
    sqlite3_finalize(st);
    return r;
}
int mdb_song_subtrack(const char *path, int pos_id, int *track, int *is_cue, int *is_iso){
    return song_subtrack_core(path, pos_id, NULL, 0, track, is_cue, is_iso);
}
int mdb_song_subtrack_verified(const char *path, int pos_id, const char *title, int *track, int *is_cue, int *is_iso){
    return song_subtrack_core(path, pos_id, title, 1, track, is_cue, is_iso);
}
int mdb_song_multi(const char *path){
    if(!path || !path[0]) return 0;
    sqlite3 *d = mdb_core_db(); if(!d) return 0;
    sqlite3_stmt *st; int r = 0;
    if(sqlite3_prepare_v2(d, "SELECT COUNT(DISTINCT IFNULL(TRACK,0)||'/'||IFNULL(IS_CUE,0)||'/'||IFNULL(IS_ISO,0)) FROM SONG WHERE PATH=?1;", -1, &st, NULL) != SQLITE_OK) return 0;
    sqlite3_bind_text(st, 1, path, -1, SQLITE_STATIC);
    if(sqlite3_step(st) == SQLITE_ROW) r = sqlite3_column_int(st, 0) > 1;
    sqlite3_finalize(st);
    return r;
}
int mdb_playlist_add_subtrack(long pid, const char *path, int track, int *hard_err){
    if(hard_err) *hard_err = 0;
    if(pid<=0 || !path || !path[0]) return 0;
    sqlite3 *d = mdb_core_db(); if(!d){ if(hard_err) *hard_err = 1; return 0; }
    sqlite3_stmt *st;
    if(sqlite3_prepare_v2(d, PL_ADD_SUBTRACK_SQL, -1, &st, NULL) != SQLITE_OK){ if(hard_err) *hard_err = 1; return 0; }
    int ok = pl_insert_step(st, pid, path, track, 1);
    sqlite3_finalize(st);
    if(!ok){ if(hard_err) *hard_err = 1; return 0; }
    return (sqlite3_changes(d) > 0) ? 1 : 0;
}
int mdb_playlist_has_subtrack(long pid, const char *path, int track){
    if(pid<=0 || !path || !path[0]) return 0;
    sqlite3 *d = mdb_core_db(); if(!d) return 0;
    sqlite3_stmt *st;
    if(sqlite3_prepare_v2(d, "SELECT 1 FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=? AND PATH=? AND IFNULL(TRACK,0)=? LIMIT 1;",
                          -1, &st, NULL) != SQLITE_OK) return 0;
    sqlite3_bind_int64(st, 1, pid); sqlite3_bind_text(st, 2, path, -1, SQLITE_STATIC); sqlite3_bind_int(st, 3, track);
    int yes = (sqlite3_step(st) == SQLITE_ROW);
    sqlite3_finalize(st);
    return yes;
}
int mdb_playlist_add_group(long pid, const char *col, const char *val){
    if(pid<=0 || !col || !val || !val[0]) return 0;
    if(strcmp(col,"ALBUM") && strcmp(col,"ARTIST") && strcmp(col,"GENRE")) return 0;
    sqlite3 *d = mdb_core_db(); if(!d) return 0;
    char sql[1600];
    snprintf(sql, sizeof sql,
             "INSERT OR IGNORE INTO CUSTOM_PLAYLIST (" PL_COLS ") SELECT ?1," PL_SRC " FROM SONG S WHERE S.%s=?2 " PL_NODUP
             " GROUP BY S.PATH,IFNULL(S.TRACK,0) ORDER BY MIN(S.ID);", col);
    sqlite3_stmt *st;
    if(sqlite3_prepare_v2(d, sql, -1, &st, NULL) != SQLITE_OK) return 0;
    sqlite3_bind_int64(st, 1, pid);
    sqlite3_bind_text(st, 2, val, -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(st); sqlite3_finalize(st);
    return (rc == SQLITE_DONE) ? sqlite3_changes(d) : 0;
}
int mdb_playlist_add_ids(long pid, const int *ids, int n){
    if(pid <= 0 || !ids || n <= 0) return 0;
    sqlite3 *d = mdb_core_db(); if(!d) return -1;
    sqlite3_stmt *st;
    int owns_txn;
    if(!mdb_core_sp_begin(d, "pladdids", &owns_txn)) return -1;
    if(sqlite3_prepare_v2(d, "INSERT OR IGNORE INTO CUSTOM_PLAYLIST (" PL_COLS ") SELECT ?1," PL_SRC " FROM SONG S WHERE S.ID=?2 " PL_NODUP ";",
                          -1, &st, NULL) != SQLITE_OK){ mdb_core_sp_abort(d, "pladdids", owns_txn); return -1; }
    int added = 0, ok = 1;
    for(int i = 0; i < n && ok; i++){
        sqlite3_reset(st); sqlite3_bind_int64(st, 1, pid); sqlite3_bind_int(st, 2, ids[i]);
        if(sqlite3_step(st) != SQLITE_DONE) ok = 0; else if(sqlite3_changes(d) > 0) added++;
    }
    sqlite3_finalize(st);
    if(ok && mdb_core_sp_commit(d, "pladdids", owns_txn)) return added;
    mdb_core_sp_abort(d, "pladdids", owns_txn);
    return -1;
}
int mdb_playlist_has_song(long pid, const char *path){
    if(pid<=0 || !path || !path[0]) return 0;
    sqlite3 *d = mdb_core_db(); if(!d) return 0;
    sqlite3_stmt *st;
    if(sqlite3_prepare_v2(d, "SELECT 1 FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=? AND PATH=? LIMIT 1;",
                          -1, &st, NULL) != SQLITE_OK) return 0;
    sqlite3_bind_int64(st, 1, pid);
    sqlite3_bind_text(st, 2, path, -1, SQLITE_STATIC);
    int yes = (sqlite3_step(st) == SQLITE_ROW);
    sqlite3_finalize(st);
    return yes;
}
int mdb_playlist_remove_at(long pid, int position){
    if(pid<=0 || position<=0) return 0;
    sqlite3 *d = mdb_core_db(); if(!d) return 0;
    sqlite3_stmt *st;
    const char *sql =
        "DELETE FROM CUSTOM_PLAYLIST WHERE ID = ("
        "SELECT ID FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=?1 ORDER BY ID LIMIT 1 OFFSET ?2);";
    if(sqlite3_prepare_v2(d, sql, -1, &st, NULL) != SQLITE_OK) return 0;
    sqlite3_bind_int64(st, 1, pid);
    sqlite3_bind_int(st, 2, position-1);
    int rc = sqlite3_step(st); sqlite3_finalize(st);
    return (rc == SQLITE_DONE && sqlite3_changes(d) > 0) ? 1 : 0;
}
static void pl_sanitize(const char *name, char *out, int cap){
    int j=0;
    for(const char *s = (name && name[0]) ? name : "playlist"; *s && j < cap - 1; s++){
        char c = *s;
        out[j++] = ((c>='0'&&c<='9')||(c>='A'&&c<='Z')||(c>='a'&&c<='z')||c==' '||c=='-'||c=='_') ? c : '_';
    }
    out[j] = 0;
    if(!out[0]){ out[0]='p'; out[1]=0; }
}
static int pl_export_is_ours(const char *path, const char *name){
    FILE *f = fopen(path, "r"); if(!f) return 0;
    char line[256]; int ok = 0, i = 0;
    while(i < 8 && fgets(line, sizeof line, f)){
        if(i == 0 && strncmp(line, "#EXTM3U", 7) != 0) break;
        if(strncmp(line, "#PLAYLIST:", 10) == 0){
            char *v = line + 10; size_t L = strlen(v);
            while(L && (v[L-1]=='\n' || v[L-1]=='\r')) v[--L] = 0;
            if(name && strcmp(v, name) == 0) ok = 1;
            break;
        }
        i++;
    }
    fclose(f);
    return ok;
}
typedef struct { char *path; int track; int subtrack; } m3u_exp_row_t;
static void m3u_exp_rows_free(m3u_exp_row_t *rows, int n){
    for(int i = 0; i < n; i++) free(rows[i].path);
    free(rows);
}

static int mdb_playlist_export_leased(long pid, const char *name, char *outname, int cap){
    if(pid<=0) return 0;
    sqlite3 *d = mdb_core_db(); if(!d) return 0;
    char safe[96]; pl_sanitize(name, safe, sizeof safe);
    long long uid = 0; int have_uid = 0;
    { sqlite3_stmt *st;
      if(sqlite3_prepare_v2(d, "SELECT UID FROM DISKOS_PL_EXPORT WHERE PID=?;", -1, &st, NULL) == SQLITE_OK){
          sqlite3_bind_int64(st, 1, pid);
          if(sqlite3_step(st) == SQLITE_ROW){ uid = sqlite3_column_int64(st, 0); have_uid = 1; }
          sqlite3_finalize(st);
      } }
    if(!have_uid && sqlite3_exec(d, "BEGIN IMMEDIATE;", 0, 0, 0) == SQLITE_OK){
        long long u = diskos_next_export_uid(d);
        int okk = (u > 0) && diskos_assign_export_uid_val(d, pid, u);
        if(okk && sqlite3_exec(d, "COMMIT;", 0, 0, 0) == SQLITE_OK){ uid = u; have_uid = 1; }
        else sqlite3_exec(d, "ROLLBACK;", 0, 0, 0);
    }
    if(!have_uid) return 0;
    char base[160];
    snprintf(base, sizeof base, "%s-%lld", safe, uid);
    char path[200]; snprintf(path, sizeof path, "/tmp/sdcard/%s.m3u", base);
    if(access(path, F_OK) == 0 && !pl_export_is_ours(path, name)){
        int found = 0;
        for(int nsfx = 2; nsfx <= 999; nsfx++){
            char cand[200]; snprintf(cand, sizeof cand, "/tmp/sdcard/%s_%d.m3u", base, nsfx);
            if(access(cand, F_OK) != 0 || pl_export_is_ours(cand, name)){
                char nb[176]; snprintf(nb, sizeof nb, "%s_%d", base, nsfx);
                snprintf(base, sizeof base, "%s", nb);
                snprintf(path, sizeof path, "%s", cand);
                found = 1; break;
            }
        }
        if(!found) return 0;
    }
    m3u_exp_row_t *rows = NULL;
    int nrows = 0, cap_rows = 0, rows_ok = 1;
    sqlite3_stmt *st = NULL;
    int rc = SQLITE_ERROR;
    if(sqlite3_prepare_v2(d, "SELECT PATH,IFNULL(TRACK,0),(IFNULL(IS_CUE,0)<>0 OR IFNULL(IS_ISO,0)<>0) FROM CUSTOM_PLAYLIST "
                             "WHERE PLAYLIST_ID=? ORDER BY ID;", -1, &st, NULL) == SQLITE_OK){
        if(sqlite3_bind_int64(st, 1, pid) == SQLITE_OK){
            while((rc = sqlite3_step(st)) == SQLITE_ROW){
                const char *p = colt(st, 0);
                if(!p || !p[0]) continue;
                if(nrows == cap_rows){
                    int nc = cap_rows ? cap_rows * 2 : 64;
                    m3u_exp_row_t *nr = realloc(rows, (size_t)nc * sizeof *nr);
                    if(!nr){ rows_ok = 0; break; }
                    rows = nr; cap_rows = nc;
                }
                char *dup = strdup(p);
                if(!dup){ rows_ok = 0; break; }
                rows[nrows].path = dup;
                rows[nrows].track = sqlite3_column_int(st, 1);
                rows[nrows].subtrack = sqlite3_column_int(st, 2);
                nrows++;
            }
        }
    }
    sqlite3_finalize(st);
    if(!rows_ok || rc != SQLITE_DONE){ m3u_exp_rows_free(rows, nrows); return 0; }
    char tmp[64];  snprintf(tmp, sizeof tmp, "/tmp/sdcard/.diskos-export-XXXXXX");
    if(!mdb_core_sd_write_begin()){ m3u_exp_rows_free(rows, nrows); return 0; }
    int tfd = mkstemp(tmp);
    if(tfd < 0){ m3u_exp_rows_free(rows, nrows); mdb_core_sd_write_end(); return 0; }
    FILE *f = fdopen(tfd, "w");
    if(!f){ close(tfd); unlink(tmp); m3u_exp_rows_free(rows, nrows); mdb_core_sd_write_end(); return 0; }
    int ok = 1;
    if(fprintf(f, "#EXTM3U\n") < 0) ok = 0;
    if(name && name[0]){
        char nm1[160]; int k=0;
        for(const char *s=name; *s && k<(int)sizeof nm1-1; s++){ char c=*s; if(c!='\r'&&c!='\n') nm1[k++]=c; }
        nm1[k]=0;
        if(nm1[0] && fprintf(f, "#PLAYLIST:%s\n", nm1) < 0) ok = 0;
    }
    for(int i = 0; ok && i < nrows; i++){
        if(rows[i].subtrack && fprintf(f, "%s%d\n", M3U_TRACK_TAG, rows[i].track) < 0) ok = 0;
        if(ok && fprintf(f, "%s\n", rows[i].path) < 0) ok = 0;
    }
    if(ferror(f)) ok = 0;
    if(fflush(f) != 0) ok = 0;
    if(ok){
        int fd = fileno(f);
        if(fd >= 0 && fsync(fd) != 0 && errno != EINVAL && errno != ENOSYS && errno != EOPNOTSUPP) ok = 0;
    }
    if(fclose(f) != 0) ok = 0;
    if(ok && rename(tmp, path) != 0) ok = 0;
    if(ok){
        int dfd = open("/tmp/sdcard", O_RDONLY | O_DIRECTORY);
        if(dfd >= 0){ fsync(dfd); close(dfd); }
    }
    if(!ok) unlink(tmp);
    mdb_core_sd_write_end();
    if(ok && outname && cap > 0) snprintf(outname, cap, "%s.m3u", base);
    m3u_exp_rows_free(rows, nrows);
    return ok;
}
int mdb_playlist_rename(long pid, const char *name){
    if(pid<=0) return 0;
    sqlite3 *d = mdb_core_db(); if(!d) return 0;
    int owns_txn;
    if(!mdb_core_sp_begin(d, "plrename", &owns_txn)) return 0;
    sqlite3_stmt *st; int ok = 0;
    if(sqlite3_prepare_v2(d, "UPDATE PLAYLIST_INFO SET NAME=? WHERE ID=?;", -1, &st, NULL) == SQLITE_OK){
        sqlite3_bind_text(st, 1, name?name:"", -1, SQLITE_STATIC);
        sqlite3_bind_int64(st, 2, pid);
        ok = sqlite3_step(st) == SQLITE_DONE && sqlite3_changes(d) > 0;
        sqlite3_finalize(st);
    }
    if(ok && !stock_index_put(d, pid, name)) ok = 0;
    if(ok && mdb_core_sp_commit(d, "plrename", owns_txn)) return 1;
    mdb_core_sp_abort(d, "plrename", owns_txn);
    return 0;
}
int mdb_playlist_delete(long pid){
    if(pid<=0) return 0;
    sqlite3 *d = mdb_core_db(); if(!d) return 0;
    int owns_txn;
    if(!mdb_core_sp_begin(d, "pldel", &owns_txn)) return 0;
    sqlite3_stmt *st;
    int memb_ok = 0, info_ok = 0, changed = 0, ok = 1;
    char qs[80]; snprintf(qs, sizeof qs, "SELECT COUNT(*) FROM PLAYLIST_INFO WHERE ID=%ld;", pid);
    int q; if(mdb_scalar_i64(d, qs, &q) != 1 || !q){ mdb_core_sp_abort(d, "pldel", owns_txn); return 0; }
    if(sqlite3_prepare_v2(d, "DELETE FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=?;", -1, &st, NULL) == SQLITE_OK){
        sqlite3_bind_int64(st, 1, pid); memb_ok = (sqlite3_step(st) == SQLITE_DONE); sqlite3_finalize(st);
    }
    if(memb_ok && sqlite3_prepare_v2(d, "DELETE FROM PLAYLIST_INFO WHERE ID=?;", -1, &st, NULL) == SQLITE_OK){
        sqlite3_bind_int64(st, 1, pid);
        if(sqlite3_step(st) == SQLITE_DONE){ info_ok = 1; changed = (sqlite3_changes(d) > 0); }
        sqlite3_finalize(st);
    }
    if(memb_ok && info_ok && !stock_index_drop(d, pid)) info_ok = 0;
    if(memb_ok && info_ok){
        char fq[80]; snprintf(fq, sizeof fq, "DELETE FROM DISKOS_PL_SYNCED WHERE PID=%ld;", pid);
        if(sqlite3_exec(d, fq, 0, 0, 0) != SQLITE_OK) ok = 0;
    }
    if(memb_ok && info_ok && ok && mdb_core_sp_commit(d, "pldel", owns_txn)) return changed;
    mdb_core_sp_abort(d, "pldel", owns_txn);
    return 0;
}
int mdb_playlist_songs(long pid, mdb_song_t *out, int cap){
    if(pid<=0) return 0;
    sqlite3 *d = mdb_core_db(); if(!d) return 0;
    sqlite3_stmt *st;
    const char *sql =
        "SELECT IFNULL(TITLE,IFNULL(NAME,'Untitled')),IFNULL(ARTIST,''),IFNULL(DURATION,0) "
        "FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=? ORDER BY ID;";
    if(sqlite3_prepare_v2(d, sql, -1, &st, NULL) != SQLITE_OK) return 0;
    sqlite3_bind_int64(st, 1, pid);
    int n=0;
    while(n<cap && sqlite3_step(st) == SQLITE_ROW){
        snprintf(out[n].title,  MDB_STR, "%s", colt(st,0));
        snprintf(out[n].artist, MDB_STR, "%s", colt(st,1));
        out[n].album[0]=0; out[n].album_h=0; out[n].genre[0]=0;
        out[n].dur_ms = sqlite3_column_int(st,2); out[n].id = 0;
        trim(out[n].title); trim(out[n].artist);
        n++;
    }
    sqlite3_finalize(st);
    return n;
}

int mdb_playlist_count(long pid){
    sqlite3 *d = mdb_core_db(); if(!d) return 0;
    sqlite3_stmt *st;
    if(sqlite3_prepare_v2(d, "SELECT COUNT(*) FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=?;", -1, &st, NULL) != SQLITE_OK) return 0;
    sqlite3_bind_int64(st, 1, pid);
    int n=0; if(sqlite3_step(st) == SQLITE_ROW) n = sqlite3_column_int(st,0);
    sqlite3_finalize(st);
    return n;
}

static long playlist_id_by_file_name_on(sqlite3 *d, const char *stem){
    if(!d || !strchr(stem, '_')) return 0;
    sqlite3_stmt *st; long id = 0; int hits = 0;
    if(sqlite3_prepare_v2(d, "SELECT ID, NAME FROM PLAYLIST_INFO;", -1, &st, NULL) != SQLITE_OK) return 0;
    while(sqlite3_step(st) == SQLITE_ROW){
        const char *nm = colt(st, 1); size_t k = 0;
        for(; nm[k] && stem[k]; k++){
            char c = nm[k] && strchr("\"*/:<>?\\|", nm[k]) ? '_' : nm[k];
            if(c != stem[k]) break;
        }
        if(!nm[k] && !stem[k]){ id = (long)sqlite3_column_int64(st, 0); hits++; }
    }
    sqlite3_finalize(st);
    return hits == 1 ? id : 0;
}
static int like_escape(const char *s, char *out, int cap){
    int j=0;
    for(; *s; s++){
        int need = (*s=='%'||*s=='_'||*s=='\\') ? 2 : 1;
        if(j + need > cap - 1) return 0;
        if(need==2) out[j++]='\\';
        out[j++]=*s;
    }
    out[j]=0; return 1;
}
#define M3U_SFX_MAX_ROWS   40000
#define M3U_SFX_MAX_KEY    700
#define M3U_SFX_MAX_SLOTS  (1u << 17)
#define M3U_SFX_MAX_POOL   (4u << 20)
typedef struct {
    uint32_t key_off;
    uint32_t path_off;
    uint32_t count;
} m3u_sfx_slot_t;
typedef struct {
    m3u_sfx_slot_t *slot;
    uint32_t cap, used;
    char *pool;
    size_t pool_len, pool_cap;
} m3u_sfx_idx_t;
static uint32_t m3u_sfx_hash(const char *s){
    uint32_t h = 2166136261u;
    for(; *s; s++){
        unsigned char c = (unsigned char)*s;
        if(c >= 'A' && c <= 'Z') c = (unsigned char)(c + ('a' - 'A'));
        h = (h ^ c) * 16777619u;
    }
    return h;
}
static int m3u_sfx_eq_ci(const char *a, const char *b){
    for(;; a++, b++){
        unsigned char ca = (unsigned char)*a, cb = (unsigned char)*b;
        if(ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca + ('a' - 'A'));
        if(cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb + ('a' - 'A'));
        if(ca != cb) return 0;
        if(!ca) return 1;
    }
}
static void m3u_sfx_free(m3u_sfx_idx_t *ix){
    free(ix->slot);
    free(ix->pool);
    memset(ix, 0, sizeof *ix);
}
static int m3u_sfx_rehash(m3u_sfx_idx_t *ix, uint32_t cap){
    m3u_sfx_slot_t *ns = calloc(cap, sizeof *ns);
    if(!ns) return 0;
    for(uint32_t i = 0; i < ix->cap; i++) if(ix->slot[i].key_off){
        uint32_t h = m3u_sfx_hash(ix->pool + ix->slot[i].key_off) & (cap - 1);
        while(ns[h].key_off) h = (h + 1) & (cap - 1);
        ns[h] = ix->slot[i];
    }
    free(ix->slot);
    ix->slot = ns;
    ix->cap = cap;
    return 1;
}
static int m3u_sfx_pool_put(m3u_sfx_idx_t *ix, const char *p, size_t n, uint32_t *off){
    if(ix->pool_len + n + 1 > M3U_SFX_MAX_POOL) return 0;
    if(ix->pool_len + n + 1 > ix->pool_cap){
        size_t nc = ix->pool_cap ? ix->pool_cap * 2 : 8192;
        while(nc < ix->pool_len + n + 1) nc *= 2;
        char *np = realloc(ix->pool, nc);
        if(!np) return 0;
        ix->pool = np;
        ix->pool_cap = nc;
    }
    *off = (uint32_t)ix->pool_len;
    memcpy(ix->pool + ix->pool_len, p, n);
    ix->pool[ix->pool_len + n] = 0;
    ix->pool_len += n + 1;
    return 1;
}
static int m3u_sfx_insert(m3u_sfx_idx_t *ix, uint32_t key_off, uint32_t path_off){
    if(!ix->cap && !m3u_sfx_rehash(ix, 256)) return 0;
    if((ix->used + 1) * 4 >= ix->cap * 3){
        if(ix->cap >= M3U_SFX_MAX_SLOTS) return 0;
        if(!m3u_sfx_rehash(ix, ix->cap * 2)) return 0;
    }
    const char *key = ix->pool + key_off;
    uint32_t h = m3u_sfx_hash(key) & (ix->cap - 1);
    while(ix->slot[h].key_off){
        if(m3u_sfx_eq_ci(ix->pool + ix->slot[h].key_off, key)){ ix->slot[h].count++; return 1; }
        h = (h + 1) & (ix->cap - 1);
    }
    ix->slot[h].key_off = key_off;
    ix->slot[h].path_off = path_off;
    ix->slot[h].count = 1;
    ix->used++;
    return 1;
}
static int m3u_sfx_build(sqlite3 *d, m3u_sfx_idx_t *ix){
    memset(ix, 0, sizeof *ix);
    sqlite3_stmt *st = NULL;
    if(sqlite3_prepare_v2(d, "SELECT PATH FROM SONG;", -1, &st, NULL) != SQLITE_OK) return 0;
    int ok = 1, rows = 0, rc = SQLITE_DONE;
    while(ok && (rc = sqlite3_step(st)) == SQLITE_ROW){
        const char *p = (const char *)sqlite3_column_text(st, 0);
        if(!p || !p[0]) continue;
        if(++rows > M3U_SFX_MAX_ROWS){ ok = 0; break; }
        size_t len = strlen(p);
        uint32_t path_off = 0;
        if(!m3u_sfx_pool_put(ix, p, len, &path_off)){ ok = 0; break; }
        for(size_t i = 0; i < len && ok; i++){
            if(p[i] != '/') continue;
            size_t sl = len - i - 1;
            if(!sl || sl > M3U_SFX_MAX_KEY) continue;
            if(!m3u_sfx_insert(ix, path_off + (uint32_t)(i + 1), path_off)) ok = 0;
        }
    }
    if(ok && rc != SQLITE_DONE) ok = 0;
    sqlite3_finalize(st);
    if(!ok){ m3u_sfx_free(ix); return 0; }
    return 1;
}
static const char *m3u_sfx_find(const m3u_sfx_idx_t *ix, const char *s){
    if(!ix || !ix->cap || !s || !s[0]) return NULL;
    size_t n = strlen(s);
    if(n > M3U_SFX_MAX_KEY) return NULL;
    uint32_t h = m3u_sfx_hash(s) & (ix->cap - 1);
    for(uint32_t probes = 0; probes < ix->cap; probes++){
        const m3u_sfx_slot_t *sl = &ix->slot[h];
        if(!sl->key_off) return NULL;
        if(m3u_sfx_eq_ci(ix->pool + sl->key_off, s))
            return sl->count == 1 ? ix->pool + sl->path_off : NULL;
        h = (h + 1) & (ix->cap - 1);
    }
    return NULL;
}
typedef struct { sqlite3_stmt *exact; sqlite3_stmt *like; sqlite3_stmt *subtrack; const m3u_sfx_idx_t *sfx; } song_res_st;
static void song_res_close(song_res_st *r){
    if(r->exact) sqlite3_finalize(r->exact);
    if(r->like) sqlite3_finalize(r->like);
    if(r->subtrack) sqlite3_finalize(r->subtrack);
    r->exact = NULL; r->like = NULL; r->subtrack = NULL;
}
static int song_res_open(sqlite3 *d, song_res_st *r){
    r->exact = NULL; r->like = NULL; r->subtrack = NULL; r->sfx = NULL;
    if(sqlite3_prepare_v2(d, "SELECT PATH FROM SONG WHERE PATH=? LIMIT 1;", -1, &r->exact, NULL) != SQLITE_OK ||
       sqlite3_prepare_v2(d, "SELECT PATH FROM SONG WHERE PATH LIKE ?1 ESCAPE '\\' LIMIT 2;", -1, &r->like, NULL) != SQLITE_OK ||
       sqlite3_prepare_v2(d, "SELECT 1 FROM SONG WHERE PATH=?1 AND IFNULL(TRACK,0)=?2 AND (IFNULL(IS_CUE,0)<>0 OR IFNULL(IS_ISO,0)<>0) LIMIT 1;",
                          -1, &r->subtrack, NULL) != SQLITE_OK){
        song_res_close(r); return 0;
    }
    return 1;
}
static int resolve_like(sqlite3_stmt *st, const char *like, char *out, int cap, int *herr){
    sqlite3_reset(st);
    if(sqlite3_bind_text(st, 1, like, -1, SQLITE_STATIC)!=SQLITE_OK){ if(herr)*herr=1; return 0; }
    int r1 = sqlite3_step(st);
    if(r1 != SQLITE_ROW){ if(r1 != SQLITE_DONE && herr)*herr=1; return 0; }
    const char *p = (const char*)sqlite3_column_text(st, 0);
    if(!p || !p[0]){ if(herr)*herr=1; return 0; }
    int plen = (int)strlen(p);
    int fits = (plen < cap);
    if(fits) memcpy(out, p, (size_t)plen + 1);
    int r2 = sqlite3_step(st);
    int rr = sqlite3_reset(st);
    if(r2 != SQLITE_DONE || !fits){
        if((r2 != SQLITE_DONE && r2 != SQLITE_ROW) && herr)*herr=1;
        if(cap>0) out[0]=0; return 0;
    }
    if(rr != SQLITE_OK){ if(herr)*herr=1; if(cap>0) out[0]=0; return 0; }
    return 1;
}
static int resolve_suffix(song_res_st *rs, const char *rel, char *out, int cap, int *herr){
    if(rs->sfx){
        const char *p = m3u_sfx_find(rs->sfx, rel);
        if(!p || strlen(p) >= (size_t)cap) return 0;
        snprintf(out, cap, "%s", p);
        return 1;
    }
    char esc[600], like[608];
    if(!like_escape(rel, esc, sizeof esc)) return 0;
    snprintf(like, sizeof like, "%%/%s", esc);
    return resolve_like(rs->like, like, out, cap, herr);
}
static int song_resolve(song_res_st *rs, const char *entry, char *out, int cap, int *herr){
    sqlite3_stmt *st = rs->exact;
    sqlite3_reset(st);
    int got = 0, rc;
    if(sqlite3_bind_text(st, 1, entry, -1, SQLITE_STATIC) != SQLITE_OK){ if(herr)*herr=1; rc = SQLITE_ERROR; }
    else rc = sqlite3_step(st);
    if(rc == SQLITE_ROW){
        const char *pth = (const char*)sqlite3_column_text(st, 0);
        if(pth && pth[0]){ snprintf(out, cap, "%s", pth); got = 1; }
        else if(herr)*herr=1;
    } else if(rc != SQLITE_DONE && herr)*herr=1;
    if(sqlite3_reset(st) != SQLITE_OK && herr)*herr=1;
    if(got) return 1;
    if(herr && *herr) return 0;
    const char *rel = entry; while(rel[0]=='/' || (rel[0]=='.' && rel[1]=='/')) rel += (rel[0]=='/')?1:2;
    if(!rel[0]) return 0;
    if(strchr(rel, '/') && resolve_suffix(rs, rel, out, cap, herr)) return 1;
    if(herr && *herr) return 0;
    const char *base = strrchr(rel, '/'); base = base ? base+1 : rel;
    if(!base[0]) return 0;
    if(resolve_suffix(rs, base, out, cap, herr)) return 1;
    if(!(herr && *herr))
        fprintf(stderr,"m3u resolve: '%s' unresolved (no match, ambiguous, or too long)\n", entry);
    return 0;
}
#define M3U_CLASH_MAX 100
static int playlist_same_members(sqlite3 *d, long a, long b){
    static const char *sql =
        "SELECT (SELECT COUNT(*) FROM (SELECT PATH,IFNULL(TRACK,0) FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=?1 "
        "EXCEPT SELECT PATH,IFNULL(TRACK,0) FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=?2)) + "
        "(SELECT COUNT(*) FROM (SELECT PATH,IFNULL(TRACK,0) FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=?2 "
        "EXCEPT SELECT PATH,IFNULL(TRACK,0) FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=?1));";
    sqlite3_stmt *st; int same = -1;
    if(sqlite3_prepare_v2(d, sql, -1, &st, NULL) != SQLITE_OK) return -1;
    sqlite3_bind_int64(st, 1, a); sqlite3_bind_int64(st, 2, b);
    if(sqlite3_step(st) == SQLITE_ROW) same = (sqlite3_column_int(st, 0) == 0) ? 1 : 0;
    sqlite3_finalize(st);
    return same;
}
static void utf8_fix(char *s){
    size_t n = strlen(s), i = n;
    while(i > 0 && n - i < 4 && ((unsigned char)s[i-1] & 0xC0) == 0x80) i--;
    if(i == 0) return;
    unsigned char lead = (unsigned char)s[i-1];
    size_t need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
    if(need > 1 && n - (i-1) < need) s[i-1] = 0;
    else if(need == 1 && lead >= 0x80) s[i-1] = 0;
}
static int song_subtrack_exists(sqlite3_stmt *st, const char *path, int track){
    if(sqlite3_reset(st) != SQLITE_OK) return 0;
    if(sqlite3_bind_text(st, 1, path, -1, SQLITE_STATIC) != SQLITE_OK) return 0;
    if(sqlite3_bind_int(st, 2, track) != SQLITE_OK) return 0;
    int yes = (sqlite3_step(st) == SQLITE_ROW);
    sqlite3_reset(st);
    return yes;
}
#define M3U_MAX_BYTES (4L * 1024 * 1024)
static int m3u_body_line(const char **cur, const char *end, char *out){
    const char *s = *cur;
    if(s >= end) return 0;
    const char *nl = memchr(s, '\n', (size_t)(end - s));
    const char *e = nl ? nl : end;
    *cur = nl ? nl + 1 : end;
    size_t seg = (size_t)(e - s);
    if(seg >= 700 && s[699] != '\r') return -1;
    size_t take = seg < 699 ? seg : 699;
    const char *cr = memchr(s, '\r', take);
    size_t len = cr ? (size_t)(cr - s) : take;
    memcpy(out, s, len);
    out[len] = 0;
    return 1;
}
typedef struct {
    song_res_st rs;
    sqlite3_stmt *add_song;
    sqlite3_stmt *add_subtrack;
    m3u_sfx_idx_t sfx;
    int sfx_ready, sfx_tried;
} m3u_ctx_t;
typedef struct { char *path; int track; int want_track; } m3u_entry_t;
static void m3u_entries_free(m3u_entry_t *e, int n){
    for(int i = 0; i < n; i++) free(e[i].path);
    free(e);
}
static void m3u_ctx_close(m3u_ctx_t *c){
    if(c->add_song) sqlite3_finalize(c->add_song);
    if(c->add_subtrack) sqlite3_finalize(c->add_subtrack);
    if(c->sfx_ready) m3u_sfx_free(&c->sfx);
    song_res_close(&c->rs);
    memset(c, 0, sizeof *c);
}
static int m3u_ctx_open(sqlite3 *d, m3u_ctx_t *c){
    memset(c, 0, sizeof *c);
    if(!song_res_open(d, &c->rs)) return 0;
    if(sqlite3_prepare_v2(d, PL_ADD_SONG_SQL, -1, &c->add_song, NULL) != SQLITE_OK ||
       sqlite3_prepare_v2(d, PL_ADD_SUBTRACK_SQL, -1, &c->add_subtrack, NULL) != SQLITE_OK){
        m3u_ctx_close(c); return 0;
    }
    return 1;
}
static void m3u_ctx_sfx(sqlite3 *d, m3u_ctx_t *c){
    if(c->sfx_tried) return;
    c->sfx_tried = 1;
    if(m3u_sfx_build(d, &c->sfx)){ c->sfx_ready = 1; c->rs.sfx = &c->sfx; }
}
static sqlite3 *m3u_open_db(void){
    if(!mdb_core_db()) return NULL;
    sqlite3 *d = NULL;
    if(sqlite3_open_v2(mdb_core_path(), &d, SQLITE_OPEN_READWRITE | SQLITE_OPEN_FULLMUTEX, NULL) != SQLITE_OK){
        if(d) sqlite3_close_v2(d);
        return NULL;
    }
    sqlite3_busy_timeout(d, 2000);
    return d;
}
static int import_m3u_file(sqlite3 *d, const char *m3u_path, m3u_ctx_t *c){
    FILE *fp = fopen(m3u_path, "r"); if(!fp) return 0;
    struct stat fst;
    if(fstat(fileno(fp), &fst) != 0 || fst.st_size > M3U_MAX_BYTES){ fclose(fp); return 0; }
    long cap = fst.st_size < M3U_MAX_BYTES ? (long)fst.st_size + 1 : M3U_MAX_BYTES + 1;
    int from_directive = 0;
    const char *b = strrchr(m3u_path, '/'); b = b ? b+1 : m3u_path;
    char name[512]; snprintf(name, sizeof name, "%s", b);
    char *dot = strrchr(name, '.'); if(dot) *dot = 0;
    { char hl[192];
      for(;;){
          int n = 0, ch, overlong = 0, binary = 0;
          while((ch = fgetc(fp)) != EOF && ch != '\n'){
              if(ch == 0) binary = 1;
              if(n < (int)sizeof hl - 1) hl[n++] = (char)ch; else overlong = 1;
          }
          if(ch == EOF && n == 0) break;
          if(binary || overlong) break;
          if(n > 0 && hl[n-1] == '\r') n--;
          hl[n] = 0;
          char *q = hl;
          if((unsigned char)q[0]==0xEF && (unsigned char)q[1]==0xBB && (unsigned char)q[2]==0xBF) q += 3;
          while(*q==' '||*q=='\t') q++;
          if(!*q) continue;
          if(!strncmp(q, "#PLAYLIST:", 10)){
              char v[192]; snprintf(v, sizeof v, "%s", q+10);
              trim(v);
              if(v[0]){ snprintf(name, sizeof name, "%s", v); from_directive = 1; break; }
              continue;
          }
          if(*q != '#') break;
      }
      rewind(fp);
    }
    utf8_fix(name);
    trim(name);
    if(strlen(name) > 139){
        unsigned h = 2166136261u; for(const unsigned char *q = (const unsigned char *)name; *q; q++){ h ^= *q; h *= 16777619u; }
        int cut = 130; while(cut > 0 && ((unsigned char)name[cut] & 0xC0) == 0x80) cut--;
        snprintf(name + cut, sizeof name - (size_t)cut, "~%08x", h);
    }
    char dir[600];
    if(snprintf(dir, sizeof dir, "%s", m3u_path) >= (int)sizeof dir){ fclose(fp); return 0; }
    char *sl = strrchr(dir, '/'); if(sl) *sl = 0; else dir[0] = 0;
    char *buf = malloc((size_t)cap);
    if(!buf){ fclose(fp); return 0; }
    size_t blen = 0;
    while(blen < (size_t)cap - 1){
        size_t n = fread(buf + blen, 1, (size_t)cap - 1 - blen, fp);
        if(n == 0) break;
        blen += n;
    }
    int read_err = ferror(fp) || fgetc(fp) != EOF;
    fclose(fp);
    if(read_err){ free(buf); return 0; }
    if(!d){ free(buf); return 0; }
    m3u_ctx_sfx(d, c);
    m3u_entry_t *ent = NULL; int nent = 0, cap_ent = 0, db_err = 0;
    int pend_track = 0, has_pend = 0;
    const char *cur = buf, *bend = buf + blen;
    char line[700]; int lr;
    while((lr = m3u_body_line(&cur, bend, line)) != 0){
        if(lr < 0){ has_pend = 0; continue; }
        char *p = line; while(*p==' '||*p=='\t') p++;
        if((unsigned char)p[0]==0xEF && (unsigned char)p[1]==0xBB && (unsigned char)p[2]==0xBF) p += 3;
        while(*p==' '||*p=='\t') p++;
        for(char *q=p; *q; q++) if(*q=='\\') *q='/';
        if(!strncmp(p, M3U_TRACK_TAG, sizeof M3U_TRACK_TAG - 1)){
            char *endp; long tv = strtol(p + sizeof M3U_TRACK_TAG - 1, &endp, 10);
            has_pend = (endp != p + sizeof M3U_TRACK_TAG - 1 && tv >= 0 && tv < 100000);
            pend_track = has_pend ? (int)tv : 0;
            continue;
        }
        if(!*p || *p=='#') continue;
        int want_track = has_pend, track_no = pend_track; has_pend = 0;
        char entry[700]; int en;
        if(*p=='/') en = snprintf(entry, sizeof entry, "%s", p);
        else        en = snprintf(entry, sizeof entry, "%s/%s", dir, p);
        int entry_ok = (en > 0 && en < (int)sizeof entry);
        char songpath[700];
        int rherr = 0;
        int found = (entry_ok && song_resolve(&c->rs, entry, songpath, sizeof songpath, &rherr));
        if(!found && !rherr) found = song_resolve(&c->rs, p, songpath, sizeof songpath, &rherr);
        if(rherr){ db_err = 1; break; }
        if(!found) continue;
        if(want_track && !song_subtrack_exists(c->rs.subtrack, songpath, track_no)){
            fprintf(stderr, "m3u import: '%s' track %d not in the library - import incomplete, rolled back\n", songpath, track_no);
            db_err = 1; break;
        }
        if(nent == cap_ent){
            int nc = cap_ent ? cap_ent * 2 : 32;
            m3u_entry_t *ne = realloc(ent, (size_t)nc * sizeof *ne);
            if(!ne){ db_err = 1; break; }
            ent = ne; cap_ent = nc;
        }
        ent[nent].path = strdup(songpath);
        if(!ent[nent].path){ db_err = 1; break; }
        ent[nent].track = track_no; ent[nent].want_track = want_track;
        nent++;
    }
    free(buf);
    if(db_err || nent == 0){ m3u_entries_free(ent, nent); return 0; }
    int owns_txn;
    if(!mdb_core_sp_begin(d, "m3uimport", &owns_txn)){ m3u_entries_free(ent, nent); return 0; }
    long clash[M3U_CLASH_MAX]; int nclash = 0;
    char cname[MDB_STR];
    snprintf(cname, sizeof cname, "%s", name);
    { unsigned char used[M3U_CLASH_MAX]; memset(used, 0, sizeof used);
      char nb[MDB_STR]; snprintf(nb, sizeof nb, "%.140s", name); utf8_fix(nb);
      size_t bl = strlen(nb), nl = strlen(name);
      sqlite3_stmt *ns; int rc = SQLITE_ERROR;
      if(sqlite3_prepare_v2(d, "SELECT ID,NAME FROM PLAYLIST_INFO;", -1, &ns, NULL) == SQLITE_OK){
          while((rc = sqlite3_step(ns)) == SQLITE_ROW){
              const char *nm = colt(ns, 1); long id = (long)sqlite3_column_int64(ns, 0); int k = 0;
              if(!strcmp(nm, name)) k = 1;
              else if(!strncmp(nm, nb, bl) && nm[bl] == ' ' && nm[bl+1] == '('){
                  char *e; long v = strtol(nm + bl + 2, &e, 10);
                  if(v >= 2 && v < M3U_CLASH_MAX && !strcmp(e, ")")) k = (int)v;
              }
              if(k){ used[k] = 1; if(nclash < M3U_CLASH_MAX) clash[nclash++] = id; }
          }
          sqlite3_finalize(ns);
      }
      if(rc != SQLITE_DONE){ m3u_entries_free(ent, nent); mdb_core_sp_abort(d, "m3uimport", owns_txn); return 0; }
      (void)nl;
      if(!used[1] && !from_directive){
          long id0 = playlist_id_by_file_name_on(d, name);
          if(id0 > 0 && nclash < M3U_CLASH_MAX){ used[1] = 1; clash[nclash++] = id0; }
      }
      if(used[1]){
          int k = 2; while(k < M3U_CLASH_MAX && used[k]) k++;
          if(k >= M3U_CLASH_MAX){ m3u_entries_free(ent, nent); mdb_core_sp_abort(d, "m3uimport", owns_txn); return 0; }
          snprintf(cname, sizeof cname, "%s (%d)", nb, k);
      }
    }
    long pid = 0; int added = 0;
    for(int i = 0; i < nent; i++){
        if(!pid){ pid = playlist_create_on(d, cname); if(pid<=0){ db_err = 1; break; } }
        int ok = ent[i].want_track
            ? pl_insert_step(c->add_subtrack, pid, ent[i].path, ent[i].track, 1)
            : pl_insert_step(c->add_song, pid, ent[i].path, 0, 0);
        if(!ok){ db_err = 1; break; }
        if(sqlite3_changes(d) > 0) added++;
    }
    m3u_entries_free(ent, nent);
    if(pid && added > 0 && !db_err){
        for(int i = 0; i < nclash; i++)
        { int sm = playlist_same_members(d, pid, clash[i]);
          if(sm < 0){ fprintf(stderr, "m3u import: could not compare with playlist %ld - import incomplete, rolled back\n", clash[i]);
                      mdb_core_sp_abort(d, "m3uimport", owns_txn); return 0; }
          if(sm){ mdb_core_sp_abort(d, "m3uimport", owns_txn); return 0; } }
        if(mdb_core_sp_commit(d, "m3uimport", owns_txn)) return added;
    }
    mdb_core_sp_abort(d, "m3uimport", owns_txn);
    return 0;
}
static int import_m3u_dir_budget(sqlite3 *d, const char *dir, int *budget, m3u_ctx_t *c){
    DIR *dp = opendir(dir); if(!dp) return 0;
    int total = 0; struct dirent *e;
    while((!budget || (budget[0] > 0 && budget[1] > 0)) && (e = readdir(dp))){
        if(budget) budget[1]--;
        const char *n = e->d_name; int L = (int)strlen(n);
        int ism3u = (L>4 && !strcasecmp(n+L-4, ".m3u")) || (L>5 && !strcasecmp(n+L-5, ".m3u8"));
        if(!ism3u) continue;
        char path[600];
        if(snprintf(path, sizeof path, "%s/%s", dir, n) >= (int)sizeof path) continue;
        if(budget) budget[0]--;
        if(import_m3u_file(d, path, c) > 0) total++;
    }
    closedir(dp);
    return total;
}
static int mdb_import_m3u_dir_leased(const char *dir){
    sqlite3 *d = m3u_open_db(); if(!d) return 0;
    m3u_ctx_t c;
    if(!m3u_ctx_open(d, &c)){ sqlite3_close_v2(d); return 0; }
    int total = import_m3u_dir_budget(d, dir, NULL, &c);
    m3u_ctx_close(&c);
    sqlite3_close_v2(d);
    return total;
}

#define M3U_WALK_DEPTH   8
#define M3U_WALK_DIRS    4096
#define M3U_WALK_FILES   512
#define M3U_WALK_ENTRIES 65536
static void import_m3u_walk(sqlite3 *d, const char *dir, int depth, int *budget, int *total, m3u_ctx_t *c){
    if(budget[0] <= 0 || budget[1] <= 0 || budget[2] <= 0) return;
    budget[0]--;
    *total += import_m3u_dir_budget(d, dir, budget + 1, c);
    if(depth >= M3U_WALK_DEPTH) return;
    DIR *dp = opendir(dir); if(!dp) return;
    struct dirent *e;
    while(budget[0] > 0 && budget[2] > 0 && (e = readdir(dp))){
        budget[2]--;
        const char *nm = e->d_name;
        if(nm[0] == '.' || !strcasecmp(nm, "System Volume Information")) continue;
        char path[600];
        if(snprintf(path, sizeof path, "%s/%s", dir, nm) >= (int)sizeof path) continue;
        int isdir = e->d_type == DT_DIR;
        if(e->d_type == DT_UNKNOWN){ struct stat st; isdir = lstat(path, &st) == 0 && S_ISDIR(st.st_mode); }
        if(isdir) import_m3u_walk(d, path, depth + 1, budget, total, c);
    }
    closedir(dp);
}
static int mdb_import_m3u_sd_leased(const char *root){
    sqlite3 *d = m3u_open_db(); if(!d) return 0;
    m3u_ctx_t c;
    if(!m3u_ctx_open(d, &c)){ sqlite3_close_v2(d); return 0; }
    int budget[3] = { M3U_WALK_DIRS, M3U_WALK_FILES, M3U_WALK_ENTRIES }, total = 0;
    import_m3u_walk(d, root, 0, budget, &total, &c);
    m3u_ctx_close(&c);
    sqlite3_close_v2(d);
    return total;
}

int mdb_playlist_num(void){
    sqlite3 *d = mdb_core_db(); if(!d) return 0;
    mdb_playlist_sync_registry();
    sqlite3_stmt *st; int n=0;
    if(sqlite3_prepare_v2(d, "SELECT COUNT(*) FROM PLAYLIST_INFO;", -1, &st, NULL) == SQLITE_OK){
        if(sqlite3_step(st) == SQLITE_ROW) n = sqlite3_column_int(st,0);
        sqlite3_finalize(st);
    }
    return n;
}

int mdb_playlists_counted(char names[][MDB_STR], long *ids, int *counts, int cap){
    sqlite3 *d = mdb_core_db(); if(!d) return 0;
    sqlite3_stmt *st;
    const char *q = counts
        ? "SELECT p.NAME,p.ID,COUNT(m.PLAYLIST_ID) FROM PLAYLIST_INFO p LEFT JOIN CUSTOM_PLAYLIST m "
          "ON m.PLAYLIST_ID=p.ID WHERE p.NAME<>? GROUP BY p.ID ORDER BY p.ADD_TIME,p.ID;"
        : "SELECT NAME,ID FROM PLAYLIST_INFO WHERE NAME<>? ORDER BY ADD_TIME,ID;";
    if(sqlite3_prepare_v2(d, q, -1, &st, NULL) != SQLITE_OK) return 0;
    sqlite3_bind_text(st, 1, MDB_BOOK_SCOPE_NAME, -1, SQLITE_STATIC);
    int n=0;
    while(n<cap && sqlite3_step(st) == SQLITE_ROW){
        snprintf(names[n], MDB_STR, "%s", colt(st,0)); trim(names[n]);
        ids[n] = (long)sqlite3_column_int64(st,1);
        if(counts) counts[n] = sqlite3_column_int(st,2);
        n++;
    }
    sqlite3_finalize(st);
    return n;
}

int mdb_playlists(char names[][MDB_STR], long *ids, int cap){
    return mdb_playlists_counted(names, ids, NULL, cap);
}
int mdb_import_m3u_dir(const char *dir){
    if(!mdb_core_sd_begin()) return 0;
    int result = mdb_import_m3u_dir_leased(dir);
    mdb_core_sd_end();
    return result;
}

int mdb_import_m3u_sd(const char *root){
    if(!mdb_core_sd_begin()) return 0;
    int result = mdb_import_m3u_sd_leased(root);
    mdb_core_sd_end();
    return result;
}

int mdb_playlist_export(long pid, const char *name, char *outname, int cap){
    if(!mdb_core_sd_begin()) return 0;
    int result = mdb_playlist_export_leased(pid, name, outname, cap);
    mdb_core_sd_end();
    return result;
}
