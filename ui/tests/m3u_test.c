/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "sqlite3.h"
#include "mdb_core.h"
#include "playlistdb.h"

#ifndef MDB_TEST_DB
#error MDB_TEST_DB
#endif
#ifndef MDB_TEST_DIR
#error MDB_TEST_DIR
#endif

int sd_io_begin(void){ return 1; }
void sd_io_end(void){}
int sd_write_begin(void){ return 1; }
void sd_write_end(void){}

static int fails;
#define CHECK(c, m) do { if(!(c)){ printf("  FAIL: %s\n", m); fails++; } else printf("  ok: %s\n", m); } while(0)

#define SCHEMA_SONG \
    "CREATE TABLE SONG (ID INTEGER PRIMARY KEY autoincrement, PATH TEXT, NAME TEXT," \
    "TITLE TEXT, ALBUM TEXT, ARTIST TEXT, GENRE TEXT, DISC INT, TRACK INT, IS_CUE INT, IS_ISO INT," \
    "IS_DSD INT, OFFSET BIGINT, DURATION BIGINT, NAME_CODE INT, TITLE_CODE INT, ALBUM_CODE INT," \
    "ARTIST_CODE INT, GENRE_CODE INT, ADD_TIME INT8, SAMPLE_RATE INT, BIT_PER_SAMPLE INT, CHANNELS INT," \
    "BIT_RATE INT, SONG_MIMETYPE TEXT, SONG_PRODUCTION_YEAR TEXT, IS_SELECT INT, ALBUM_ARTIST TEXT," \
    "ALBUM_ARTIST_CODE INT, IS_M3U INT DEFAULT 0, M3U_PATH TEXT DEFAULT '', ACCENT INTEGER DEFAULT 0, TITLE_TAG INTEGER);"

static void exec_sql(sqlite3 *c, const char *sql){
    char *err = NULL;
    if(sqlite3_exec(c, sql, NULL, NULL, &err) != SQLITE_OK){ printf("setup failed: %s\n", err); exit(2); }
}

static void setup(void){
    unlink(MDB_TEST_DB);
    sqlite3 *c = NULL;
    if(sqlite3_open(MDB_TEST_DB, &c) != SQLITE_OK) exit(2);
    exec_sql(c, SCHEMA_SONG);
    exec_sql(c, "CREATE TABLE CUSTOM_PLAYLIST (ID INTEGER PRIMARY KEY autoincrement, PLAYLIST_ID INTEGER, PATH TEXT,"
                "NAME TEXT, TITLE TEXT, ALBUM TEXT, ARTIST TEXT, GENRE TEXT, DISC INT, TRACK INT, IS_CUE INT, IS_ISO INT,"
                "IS_DSD INT, OFFSET BIGINT, DURATION BIGINT, NAME_CODE INT, TITLE_CODE INT, ALBUM_CODE INT,"
                "ARTIST_CODE INT, GENRE_CODE INT, ADD_TIME INT8, SAMPLE_RATE INT, BIT_PER_SAMPLE INT, CHANNELS INT,"
                "BIT_RATE INT, SONG_MIMETYPE TEXT, SONG_PRODUCTION_YEAR TEXT, IS_SELECT INT, ALBUM_ARTIST TEXT,"
                "ALBUM_ARTIST_CODE INT, IS_M3U INT DEFAULT 0, M3U_PATH TEXT DEFAULT '');");
    exec_sql(c, "CREATE TABLE MY_LOVE (ID INTEGER PRIMARY KEY autoincrement, PATH TEXT, NAME TEXT, TITLE TEXT,"
                "ALBUM TEXT, ARTIST TEXT, TRACK INT, IS_CUE INT, IS_ISO INT, DURATION BIGINT, NAME_CODE INT, TITLE_CODE INT);");
    exec_sql(c, "CREATE TABLE PLAYLIST_INFO (ID INTEGER PRIMARY KEY AUTOINCREMENT, NAME TEXT, ADD_TIME INT8);");
    exec_sql(c, "CREATE TABLE CUSTOM_PLAYLIST_INDEX (LIST_ID INTEGER PRIMARY KEY, LIST_NAME TEXT, M3U_PATH TEXT);");
    exec_sql(c, "CREATE TABLE LIST_SONG_0 (ID INTEGER PRIMARY KEY, TITLE TEXT, NAME TEXT, ARTIST TEXT, PATH TEXT, DURATION BIGINT, TRACK INT, IS_CUE INT, IS_ISO INT);");
    exec_sql(c, "INSERT INTO SONG (PATH,NAME,TITLE,ALBUM,ARTIST,DURATION) VALUES"
                "('/mnt/mmc/Music/Album/Mixed Case.FLAC','Mixed Case.FLAC','Mixed','Alb','Art',1000),"
                "('/mnt/mmc/Music/Album/relative.flac','relative.flac','Relative','Alb','Art',1000),"
                "('/mnt/mmc/Other/shared.flac','shared.flac','Shared A','Alb','Art',1000),"
                "('/mnt/mmc/Other2/shared.flac','shared.flac','Shared B','Alb','Art',1000),"
                "('/mnt/mmc/Music/Album/exact.flac','exact.flac','Exact','Alb','Art',1000);");
    sqlite3_close(c);
}

static long playlist_id(const char *name){
    char names[16][MDB_STR];
    long ids[16];
    int n = mdb_playlists(names, ids, 16);
    for(int i = 0; i < n; i++) if(!strcmp(names[i], name)) return ids[i];
    return 0;
}

static void test_wal(void){
    sqlite3 *c = mdb_core_db();
    CHECK(c != NULL, "core opens the injected database");
    sqlite3_stmt *st = NULL;
    char mode[16] = "";
    if(c && sqlite3_prepare_v2(c, "PRAGMA journal_mode;", -1, &st, NULL) == SQLITE_OK){
        if(sqlite3_step(st) == SQLITE_ROW){
            const char *m = (const char *)sqlite3_column_text(st, 0);
            if(m) snprintf(mode, sizeof mode, "%s", m);
        }
        sqlite3_finalize(st);
    }
    CHECK(!strcmp(mode, "wal"), "journal mode is WAL");
}

static void test_import(void){
    const char *path = MDB_TEST_DIR "/list.m3u";
    FILE *f = fopen(path, "w");
    if(!f) exit(2);
    fprintf(f, "#EXTM3U\n#PLAYLIST:Sfx Test\n");
    fprintf(f, "music/album/mixed case.flac\n");
    fprintf(f, "Music/Album/relative.flac\n");
    fprintf(f, "shared.flac\n");
    fprintf(f, "/mnt/mmc/Music/Album/exact.flac\n");
    fprintf(f, "music/album/mixed case.flac\n");
    fprintf(f, "missing.flac\n");
    fclose(f);
    CHECK(mdb_import_m3u_dir(MDB_TEST_DIR) == 1, "one playlist file imported");
    long pid = playlist_id("Sfx Test");
    CHECK(pid > 0, "playlist created");
    CHECK(mdb_playlist_count(pid) == 3, "three members stored");
    CHECK(mdb_playlist_has_song(pid, "/mnt/mmc/Music/Album/Mixed Case.FLAC") == 1, "mixed case path stored");
    CHECK(mdb_playlist_has_song(pid, "/mnt/mmc/Music/Album/relative.flac") == 1, "relative path stored");
    CHECK(mdb_playlist_has_song(pid, "/mnt/mmc/Music/Album/exact.flac") == 1, "exact path stored");
    CHECK(mdb_playlist_has_song(pid, "/mnt/mmc/Other/shared.flac") == 0, "ambiguous entry skipped");
    unlink(path);
}

static void test_import_while_ui_read_open(void){
    sqlite3 *ui_db = mdb_core_db();
    CHECK(ui_db != NULL, "ui db available");
    CHECK(sqlite3_exec(ui_db, "SAVEPOINT ui_read;", NULL, NULL, NULL) == SQLITE_OK, "ui savepoint opened");
    const char *path = MDB_TEST_DIR "/concurrent.m3u";
    FILE *f = fopen(path, "w");
    if(!f) exit(2);
    fprintf(f, "#EXTM3U\n#PLAYLIST:Concurrent Import\n/mnt/mmc/Music/Album/exact.flac\n");
    fclose(f);
    CHECK(mdb_import_m3u_dir(MDB_TEST_DIR) == 1, "import succeeds on dedicated connection while ui savepoint is active");
    CHECK(sqlite3_exec(ui_db, "RELEASE ui_read;", NULL, NULL, NULL) == SQLITE_OK, "ui savepoint still intact after import");
    long pid = playlist_id("Concurrent Import");
    CHECK(pid > 0 && mdb_playlist_count(pid) == 1, "concurrent playlist visible with 1 track");
    unlink(path);
}

int main(void){
    CHECK(mdb_core_set_path(MDB_TEST_DB) == 1, "core path injected before open");
    CHECK(!strcmp(mdb_core_path(), MDB_TEST_DB), "core reports the injected path");
    setup();
    test_wal();
    test_import();
    test_import_while_ui_read_open();
    if(fails){ printf("m3u_test: %d FAILED\n", fails); return 1; }
    printf("m3u_test: ALL PASS\n");
    return 0;
}
