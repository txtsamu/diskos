/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <sys/stat.h>
#include "sqlite3.h"
#include "mdb_core.h"
#include "playlistdb.h"

#ifndef PLDB_TEST_DB
#error PLDB_TEST_DB
#endif
#ifndef PLDB_TEST_DIR
#error PLDB_TEST_DIR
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
    unlink(PLDB_TEST_DB);
    sqlite3 *c = NULL;
    if(sqlite3_open(PLDB_TEST_DB, &c) != SQLITE_OK) exit(2);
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
                "('/mnt/mmc/Music/One.flac','One.flac','One','Alb','Art',1000),"
                "('/mnt/mmc/Music/Two.flac','Two.flac','Two','Alb','Art',2000),"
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

static char *slurp(const char *path){
    FILE *f = fopen(path, "rb");
    if(!f) return NULL;
    if(fseek(f, 0, SEEK_END) != 0){ fclose(f); return NULL; }
    long n = ftell(f);
    if(n < 0 || fseek(f, 0, SEEK_SET) != 0){ fclose(f); return NULL; }
    char *b = malloc((size_t)n + 1);
    if(!b){ fclose(f); return NULL; }
    size_t got = fread(b, 1, (size_t)n, f);
    b[got] = 0;
    fclose(f);
    return b;
}

static int copy_file(const char *src, const char *dst){
    char *b = slurp(src);
    if(!b) return 0;
    FILE *f = fopen(dst, "wb");
    if(!f){ free(b); return 0; }
    size_t n = strlen(b);
    int ok = fwrite(b, 1, n, f) == n;
    if(fclose(f) != 0) ok = 0;
    free(b);
    return ok;
}

static void test_crud(void){
    long pid = mdb_playlist_create("List A");
    CHECK(pid > 0, "playlist created");
    CHECK(playlist_id("List A") == pid, "created playlist is listed");

    CHECK(mdb_playlist_rename(pid, "List B") == 1, "playlist renamed");
    CHECK(playlist_id("List B") == pid, "renamed playlist is listed");
    CHECK(playlist_id("List A") == 0, "old name is gone");

    CHECK(mdb_playlist_add_song(pid, "/mnt/mmc/Music/One.flac") == 1, "first track added");
    CHECK(mdb_playlist_add_song(pid, "/mnt/mmc/Music/Two.flac") == 1, "second track added");
    CHECK(mdb_playlist_add_song(pid, "/mnt/mmc/Music/One.flac") == 0, "duplicate track is ignored");
    CHECK(mdb_playlist_count(pid) == 2, "two tracks stored");
    CHECK(mdb_playlist_has_song(pid, "/mnt/mmc/Music/Two.flac") == 1, "stored track is found");

    CHECK(mdb_playlist_remove_at(pid, 1) == 1, "first track removed");
    CHECK(mdb_playlist_count(pid) == 1, "one track remains");
    CHECK(mdb_playlist_has_song(pid, "/mnt/mmc/Music/One.flac") == 0, "removed track is gone");
    CHECK(mdb_playlist_add_song(pid, "/mnt/mmc/Music/One.flac") == 1, "removed track can be added back");
}

static void test_suffix_import(void){
    const char *path = PLDB_TEST_DIR "/sfx.m3u";
    FILE *f = fopen(path, "w");
    if(!f) exit(2);
    fprintf(f, "#EXTM3U\n#PLAYLIST:Sfx Test\n");
    fprintf(f, "music/album/mixed case.flac\n");
    fprintf(f, "Music/Album/relative.flac\n");
    fprintf(f, "shared.flac\n");
    fprintf(f, "/mnt/mmc/Music/Album/exact.flac\n");
    fprintf(f, "missing.flac\n");
    fclose(f);
    CHECK(mdb_import_m3u_dir(PLDB_TEST_DIR) == 1, "suffix playlist imported");
    long pid = playlist_id("Sfx Test");
    CHECK(pid > 0, "suffix playlist created");
    CHECK(mdb_playlist_count(pid) == 3, "three suffix entries resolved");
    CHECK(mdb_playlist_has_song(pid, "/mnt/mmc/Music/Album/Mixed Case.FLAC") == 1, "relative mixed case resolved");
    CHECK(mdb_playlist_has_song(pid, "/mnt/mmc/Music/Album/relative.flac") == 1, "relative directory resolved");
    CHECK(mdb_playlist_has_song(pid, "/mnt/mmc/Music/Album/exact.flac") == 1, "absolute entry resolved");
    CHECK(mdb_playlist_has_song(pid, "/mnt/mmc/Other/shared.flac") == 0, "ambiguous basename skipped");
    unlink(path);
    CHECK(mdb_playlist_delete(pid) == 1, "imported playlist deleted");
}

static void test_export_round_trip(void){
    mkdir("/tmp/sdcard", 0777);
    long pid = mdb_playlist_create("Round Trip");
    CHECK(pid > 0, "export playlist created");
    CHECK(mdb_playlist_add_song(pid, "/mnt/mmc/Music/One.flac") == 1, "export track one added");
    CHECK(mdb_playlist_add_song(pid, "/mnt/mmc/Music/Two.flac") == 1, "export track two added");

    char out[96] = "";
    CHECK(mdb_playlist_export(pid, "Round Trip", out, sizeof out) == 1, "playlist exported");
    char exported[160];
    snprintf(exported, sizeof exported, "/tmp/sdcard/%s", out);
    char *text = slurp(exported);
    CHECK(text != NULL, "exported file is readable");
    CHECK(text && !strncmp(text, "#EXTM3U\n", 8), "export starts with an M3U header");
    CHECK(text && strstr(text, "#PLAYLIST:Round Trip") != NULL, "export carries the playlist name");
    CHECK(text && strstr(text, "/mnt/mmc/Music/One.flac\n") != NULL, "export carries the first path");
    CHECK(text && strstr(text, "/mnt/mmc/Music/Two.flac\n") != NULL, "export carries the second path");
    free(text);

    const char *copy = PLDB_TEST_DIR "/roundtrip.m3u";
    CHECK(copy_file(exported, copy) == 1, "exported file copied into the import directory");
    CHECK(mdb_playlist_delete(pid) == 1, "source playlist deleted before re-import");
    CHECK(mdb_import_m3u_dir(PLDB_TEST_DIR) == 1, "exported playlist re-imported");
    long again = playlist_id("Round Trip");
    CHECK(again > 0, "round-tripped playlist is listed");
    CHECK(mdb_playlist_count(again) == 2, "round-tripped playlist has both tracks");
    CHECK(mdb_playlist_has_song(again, "/mnt/mmc/Music/One.flac") == 1, "round trip keeps the first path");
    CHECK(mdb_playlist_has_song(again, "/mnt/mmc/Music/Two.flac") == 1, "round trip keeps the second path");
    CHECK(mdb_playlist_delete(again) == 1, "round-tripped playlist deleted");

    unlink(exported);
    unlink(copy);
}

int main(void){
    CHECK(mdb_core_set_path(PLDB_TEST_DB) == 1, "core path injected before open");
    setup();
    test_crud();
    test_suffix_import();
    test_export_round_trip();
    if(fails){ printf("playlistdb_test: %d FAILED\n", fails); return 1; }
    printf("playlistdb_test: ALL PASS\n");
    return 0;
}
