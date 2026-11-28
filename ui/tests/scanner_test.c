#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include "scanner.h"
#include "sqlite3.h"

int sd_io_begin(void){ return 1; }
void sd_io_end(void){}
void ipc_note_library_commit(void){}

#ifndef SCAN_ROOT
#define SCAN_ROOT "/tmp/sdcard"
#endif
#ifndef DB_PATH
#define DB_PATH "/usr/data/fiio/db/song.db"
#endif

static void fail(const char *m){
    fprintf(stderr, "FAIL: %s\n", m);
    exit(1);
}

static void write_wav(const char *path){
    unsigned char h[44];
    memset(h, 0, sizeof h);
    memcpy(h, "RIFF", 4); *(unsigned *)(h + 4) = 36; memcpy(h + 8, "WAVE", 4);
    memcpy(h + 12, "fmt ", 4); *(unsigned *)(h + 16) = 16;
    h[20] = 1; h[22] = 2; *(unsigned *)(h + 24) = 1000; *(unsigned *)(h + 28) = 1000;
    h[32] = 1; h[34] = 8; memcpy(h + 36, "data", 4); *(unsigned *)(h + 40) = 2000;
    FILE *f = fopen(path, "wb");
    if(!f) fail(path);
    fwrite(h, 1, sizeof h, f);
    unsigned char z[2000];
    memset(z, 0, sizeof z);
    fwrite(z, 1, sizeof z, f);
    fclose(f);
}

static void make_old_db(void){
    sqlite3 *db = NULL;
    if(sqlite3_open(DB_PATH, &db) != SQLITE_OK) fail("old db open");
    const char *sql =
        "CREATE TABLE SONG (ID INTEGER PRIMARY KEY autoincrement, PATH TEXT, NAME TEXT,"
        "TITLE TEXT, ALBUM TEXT, ARTIST TEXT, GENRE TEXT, DISC INT, TRACK INT, IS_CUE INT, IS_ISO INT,"
        "IS_DSD INT, OFFSET BIGINT, DURATION BIGINT, NAME_CODE INT, TITLE_CODE INT, ALBUM_CODE INT,"
        "ARTIST_CODE INT, GENRE_CODE INT, ADD_TIME INT8, SAMPLE_RATE INT, BIT_PER_SAMPLE INT, CHANNELS INT,"
        "BIT_RATE INT, SONG_MIMETYPE TEXT, SONG_PRODUCTION_YEAR TEXT, IS_SELECT INT, ALBUM_ARTIST TEXT,"
        "ALBUM_ARTIST_CODE INT);";
    if(sqlite3_exec(db, sql, 0, 0, 0) != SQLITE_OK) fail(sqlite3_errmsg(db));
    if(sqlite3_exec(db, "CREATE TABLE PLAYLIST_INFO (ID INTEGER PRIMARY KEY AUTOINCREMENT, NAME TEXT, ADD_TIME INT8);", 0, 0, 0) != SQLITE_OK)
        fail(sqlite3_errmsg(db));
    sqlite3_close(db);
}

static void seed_row(const char *path){
    sqlite3 *db = NULL;
    sqlite3_stmt *st = NULL;
    if(sqlite3_open(DB_PATH, &db) != SQLITE_OK) fail("seed open");
    if(sqlite3_prepare_v2(db, "INSERT INTO SONG(PATH,NAME) VALUES(?1,?1);", -1, &st, NULL) != SQLITE_OK)
        fail(sqlite3_errmsg(db));
    sqlite3_bind_text(st, 1, path, -1, SQLITE_TRANSIENT);
    if(sqlite3_step(st) != SQLITE_DONE) fail("seed insert");
    sqlite3_finalize(st);
    sqlite3_close(db);
}

static int qint(const char *sql, const char *arg){
    sqlite3 *db = NULL;
    sqlite3_stmt *st = NULL;
    int v = -1;
    if(sqlite3_open(DB_PATH, &db) != SQLITE_OK) fail("open db");
    if(sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK) fail(sqlite3_errmsg(db));
    if(arg) sqlite3_bind_text(st, 1, arg, -1, SQLITE_TRANSIENT);
    if(sqlite3_step(st) == SQLITE_ROW) v = sqlite3_column_int(st, 0);
    sqlite3_finalize(st);
    sqlite3_close(db);
    return v;
}

static void scan(void){
    if(scanner_start() != 0) fail("scanner_start");
    int guard = 0;
    while(scanner_active() && guard++ < 600) usleep(50000);
    if(scanner_active()) fail("scan timeout");
    if(scanner_outcome() != SCAN_OUT_COMMITTED){ fprintf(stderr, "outcome=%d\n", scanner_outcome()); fail("outcome"); }
}

static int has_index(const char *name){
    return qint("SELECT COUNT(*) FROM sqlite_master WHERE type='index' AND name=?1;", name) == 1;
}

int main(void){
    char p[512];
    mkdir(SCAN_ROOT, 0755);
    make_old_db();
    snprintf(p, sizeof p, "%s/GONE.MP3", SCAN_ROOT);
    seed_row(p);
    seed_row("/tmp/diskos-outside/KEEP.MP3");

    snprintf(p, sizeof p, "%s/a.wav", SCAN_ROOT); write_wav(p);
    snprintf(p, sizeof p, "%s/UPPER.WAV", SCAN_ROOT); write_wav(p);
    snprintf(p, sizeof p, "%s/cue.wav", SCAN_ROOT); write_wav(p);
    snprintf(p, sizeof p, "%s/album.cue", SCAN_ROOT);
    { FILE *f = fopen(p, "wb"); if(!f) fail(p);
      fputs("FILE \"cue.wav\" WAVE\n  TRACK 01 AUDIO\n    TITLE \"One\"\n    INDEX 01 00:00:00\n", f); fclose(f); }
    snprintf(p, sizeof p, "%s/Mixed.M4B", SCAN_ROOT);
    { FILE *f = fopen(p, "wb"); if(!f) fail(p); fputs("not a real mp4", f); fclose(f); }

    scan();
    if(!has_index("diskos_song_path") || !has_index("diskos_song_album") || !has_index("diskos_song_artist")
       || !has_index("diskos_song_album_artist") || !has_index("diskos_song_genre"))
        fail("SONG indexes missing after scan");
    if(!has_index("diskos_pli_name")) fail("PLAYLIST_INFO index missing after scan");
    snprintf(p, sizeof p, "%s/cue.wav", SCAN_ROOT);
    if(qint("SELECT COUNT(*) FROM SONG WHERE PATH=?1 AND COALESCE(IS_CUE,0)=1;", p) != 1) fail("cue track not imported");
    if(qint("SELECT COUNT(*) FROM SONG WHERE PATH=?1;", p) != 1) fail("cue track not imported once");
    snprintf(p, sizeof p, "%s/Mixed.M4B", SCAN_ROOT);
    if(qint("SELECT COUNT(*) FROM SONG WHERE PATH=?1;", p) != 0) fail("uppercase m4b left in SONG");
    if(qint("SELECT COUNT(*) FROM BOOKS WHERE PATH=?1;", p) != 1) fail("uppercase m4b not in BOOKS");
    snprintf(p, sizeof p, "%s/UPPER.WAV", SCAN_ROOT);
    if(qint("SELECT COUNT(*) FROM SONG WHERE PATH=?1;", p) != 1) fail("uppercase wav not scanned");
    snprintf(p, sizeof p, "%s/GONE.MP3", SCAN_ROOT);
    if(qint("SELECT COUNT(*) FROM SONG WHERE PATH=?1;", p) != 0) fail("uppercase absent row not pruned");
    if(qint("SELECT COUNT(*) FROM SONG WHERE PATH=?1;", "/tmp/diskos-outside/KEEP.MP3") != 1) fail("outside row pruned");

    snprintf(p, sizeof p, "%s/UPPER.WAV", SCAN_ROOT);
    unlink(p);
    scan();
    if(qint("SELECT COUNT(*) FROM SONG WHERE PATH=?1;", p) != 0) fail("uppercase wav not pruned");
    snprintf(p, sizeof p, "%s/a.wav", SCAN_ROOT);
    if(qint("SELECT COUNT(*) FROM SONG WHERE PATH=?1;", p) != 1) fail("lowercase wav missing");

    printf("scanner mixed-case paths: ok\n");
    return 0;
}
