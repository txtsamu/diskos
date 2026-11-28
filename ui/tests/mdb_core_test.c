/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include "sqlite3.h"
#include "mdb_core.h"

#ifndef MDB_CORE_TEST_DB
#error MDB_CORE_TEST_DB
#endif

int sd_io_begin(void){ return 1; }
void sd_io_end(void){}
int sd_write_begin(void){ return 1; }
void sd_write_end(void){}

static int fails;
#define CHECK(c, m) do { if(!(c)){ printf("  FAIL: %s\n", m); fails++; } else printf("  ok: %s\n", m); } while(0)

static int exec_sql(sqlite3 *d, const char *sql){
    return sqlite3_exec(d, sql, NULL, NULL, NULL) == SQLITE_OK;
}

static int pragma_int(sqlite3 *d, const char *sql){
    sqlite3_stmt *st = NULL;
    int v = -1;
    if(sqlite3_prepare_v2(d, sql, -1, &st, NULL) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW)
        v = sqlite3_column_int(st, 0);
    sqlite3_finalize(st);
    return v;
}

static int exec_int(sqlite3 *d, const char *sql){
    sqlite3_stmt *st = NULL;
    int v = -1;
    if(sqlite3_prepare_v2(d, sql, -1, &st, NULL) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW)
        v = sqlite3_column_int(st, 0);
    sqlite3_finalize(st);
    return v;
}

static char journal_mode[16];

static void read_journal(sqlite3 *d){
    sqlite3_stmt *st = NULL;
    journal_mode[0] = 0;
    if(sqlite3_prepare_v2(d, "PRAGMA journal_mode;", -1, &st, NULL) == SQLITE_OK){
        if(sqlite3_step(st) == SQLITE_ROW){
            const char *m = (const char *)sqlite3_column_text(st, 0);
            if(m) snprintf(journal_mode, sizeof journal_mode, "%s", m);
        }
        sqlite3_finalize(st);
    }
}

static void make_db(void){
    unlink(MDB_CORE_TEST_DB);
    sqlite3 *c = NULL;
    if(sqlite3_open(MDB_CORE_TEST_DB, &c) != SQLITE_OK) exit(2);
    if(!exec_sql(c, "CREATE TABLE SONG (ID INTEGER PRIMARY KEY AUTOINCREMENT, PATH TEXT);")) exit(2);
    sqlite3_close(c);
}

int main(void){
    make_db();

    CHECK(mdb_core_set_path(MDB_CORE_TEST_DB) == 1, "path injected before open");
    CHECK(!strcmp(mdb_core_path(), MDB_CORE_TEST_DB), "injected path is reported");

    sqlite3 *d = mdb_core_db();
    CHECK(d != NULL, "read-write handle opens");
    read_journal(d);
    CHECK(!strcmp(journal_mode, "wal"), "journal mode is WAL");
    CHECK(pragma_int(d, "PRAGMA busy_timeout;") == 1000, "read-write busy timeout is 1000 ms");

    CHECK(mdb_core_set_path("/tmp/other.db") == 0, "path cannot change while a handle is open");
    CHECK(!strcmp(mdb_core_path(), MDB_CORE_TEST_DB), "path is unchanged after a refused injection");

    sqlite3 *ro = mdb_core_db_ro();
    CHECK(ro != NULL, "read-only handle opens");
    CHECK(pragma_int(ro, "PRAGMA busy_timeout;") == 1000, "read-only busy timeout is 1000 ms");
    CHECK(!exec_sql(ro, "INSERT INTO SONG(PATH) VALUES('ro');"), "read-only handle refuses writes");

    sqlite3 *w = mdb_core_db_w();
    CHECK(w != NULL, "writer handle opens");
    CHECK(pragma_int(w, "PRAGMA busy_timeout;") == 500, "writer busy timeout is 500 ms");

    sqlite3 *q = mdb_core_qdb();
    CHECK(q != NULL, "queue handle opens");
    CHECK(pragma_int(q, "PRAGMA busy_timeout;") == 200, "queue busy timeout is 200 ms");

    int owns = 0;
    CHECK(mdb_core_sp_begin(d, "commit_me", &owns) == 1 && owns == 1, "outer savepoint begins a transaction");
    CHECK(exec_sql(d, "INSERT INTO SONG(PATH) VALUES('kept');"), "insert inside savepoint");
    CHECK(mdb_core_sp_commit(d, "commit_me", owns) == 1, "savepoint commit returns success");
    CHECK(exec_int(d, "SELECT COUNT(*) FROM SONG WHERE PATH='kept';") == 1, "committed row is visible");

    CHECK(mdb_core_sp_begin(d, "roll_me", &owns) == 1 && owns == 1, "rollback savepoint begins a transaction");
    CHECK(exec_sql(d, "INSERT INTO SONG(PATH) VALUES('dropped');"), "insert before rollback");
    mdb_core_sp_abort(d, "roll_me", owns);
    CHECK(exec_int(d, "SELECT COUNT(*) FROM SONG WHERE PATH='dropped';") == 0, "rolled-back row is gone");
    CHECK(sqlite3_get_autocommit(d) == 1, "rollback leaves autocommit on");

    CHECK(mdb_core_sp_begin(d, "outer", &owns) == 1 && owns == 1, "nested outer begins");
    CHECK(exec_sql(d, "INSERT INTO SONG(PATH) VALUES('outer');"), "outer insert");
    int inner_owns = 1;
    CHECK(mdb_core_sp_begin(d, "inner", &inner_owns) == 1 && inner_owns == 0, "inner savepoint joins the transaction");
    CHECK(exec_sql(d, "INSERT INTO SONG(PATH) VALUES('inner_dropped');"), "inner insert");
    mdb_core_sp_abort(d, "inner", inner_owns);
    CHECK(exec_int(d, "SELECT COUNT(*) FROM SONG WHERE PATH='inner_dropped';") == 0, "inner rollback removes only its row");
    CHECK(mdb_core_sp_commit(d, "outer", owns) == 1, "outer commit succeeds");
    CHECK(exec_int(d, "SELECT COUNT(*) FROM SONG WHERE PATH='kept' OR PATH='outer';") == 2, "outer transaction kept its rows");

    mdb_core_close();
    CHECK(mdb_core_db_raw() == NULL, "close releases the handle");
    sqlite3 *again = mdb_core_db();
    CHECK(again != NULL, "a closed core reopens the same path");
    CHECK(exec_int(again, "SELECT COUNT(*) FROM SONG;") == 2, "committed rows survive the reopen");

    if(fails){ printf("mdb_core_test: %d FAILED\n", fails); return 1; }
    printf("mdb_core_test: ALL PASS\n");
    return 0;
}
