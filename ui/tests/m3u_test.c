#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "sqlite3.h"
#include "jsmn.h"
#include "sysconfig.h"

#ifndef MDB_TEST_DB
#error MDB_TEST_DB
#endif
#define sqlite3_open_v2(p, h, f, v) sqlite3_open_v2(MDB_TEST_DB, h, f, v)
#include "../musicdb.c"
#undef sqlite3_open_v2

int sysconfig_get(sc_col_t col){ (void)col; return 1; }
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

static void test_index(void){
    m3u_sfx_idx_t ix;
    CHECK(m3u_sfx_build(db(), &ix) == 1, "suffix index built");
    const char *p = m3u_sfx_find(&ix, "music/album/mixed case.flac");
    CHECK(p && !strcmp(p, "/mnt/mmc/Music/Album/Mixed Case.FLAC"), "mixed case relative lookup");
    p = m3u_sfx_find(&ix, "Music/Album/relative.flac");
    CHECK(p && !strcmp(p, "/mnt/mmc/Music/Album/relative.flac"), "relative directory lookup");
    CHECK(m3u_sfx_find(&ix, "shared.flac") == NULL, "duplicate basename is ambiguous");
    CHECK(m3u_sfx_find(&ix, "not/there.flac") == NULL, "missing suffix is not found");
    m3u_sfx_free(&ix);
}

static void test_wal(void){
    sqlite3 *c = NULL;
    sqlite3_stmt *st = NULL;
    if(sqlite3_open(MDB_TEST_DB, &c) != SQLITE_OK) exit(2);
    char mode[16] = "";
    if(sqlite3_prepare_v2(c, "PRAGMA journal_mode;", -1, &st, NULL) == SQLITE_OK){
        if(sqlite3_step(st) == SQLITE_ROW){
            const char *m = (const char *)sqlite3_column_text(st, 0);
            if(m) snprintf(mode, sizeof mode, "%s", m);
        }
        sqlite3_finalize(st);
    }
    CHECK(!strcmp(mode, "wal"), "journal mode is WAL");
    sqlite3_close(c);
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
    CHECK(import_m3u_file(path) == 3, "three entries imported");
    long pid = playlist_id_by_name("Sfx Test");
    CHECK(pid > 0, "playlist created");
    CHECK(mdb_playlist_count(pid) == 3, "three members stored");
    CHECK(mdb_playlist_has_song(pid, "/mnt/mmc/Music/Album/Mixed Case.FLAC") == 1, "mixed case path stored");
    CHECK(mdb_playlist_has_song(pid, "/mnt/mmc/Music/Album/relative.flac") == 1, "relative path stored");
    CHECK(mdb_playlist_has_song(pid, "/mnt/mmc/Music/Album/exact.flac") == 1, "exact path stored");
    CHECK(mdb_playlist_has_song(pid, "/mnt/mmc/Other/shared.flac") == 0, "ambiguous entry skipped");
    unlink(path);
}

int main(void){
    setup();
    test_index();
    test_wal();
    test_import();
    if(fails){ printf("m3u_test: %d FAILED\n", fails); return 1; }
    printf("m3u_test: ALL PASS\n");
    return 0;
}
