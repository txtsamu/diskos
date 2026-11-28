/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#ifndef MDB_CORE_H
#define MDB_CORE_H

#include "sqlite3.h"

#define MDB_STR 160

typedef struct {
    int  id;
    char title[MDB_STR];
    char artist[MDB_STR];
    char artist_group[MDB_STR];
    char album[MDB_STR];
    unsigned album_h;
    char genre[MDB_STR];
    int  dur_ms;
    int  track;
    int  love_id;
    int  code_artist, code_album, code_genre, code_group;
} mdb_song_t;

int         mdb_core_set_path(const char *path);
const char *mdb_core_path(void);
void        mdb_core_close(void);

sqlite3 *mdb_core_db(void);
sqlite3 *mdb_core_db_raw(void);
sqlite3 *mdb_core_db_ro(void);
sqlite3 *mdb_core_db_w(void);
void     mdb_core_db_w_lock(void);
void     mdb_core_db_w_unlock(void);
sqlite3 *mdb_core_qdb(void);

int  mdb_core_table_has_col(sqlite3 *d, const char *table, const char *col);
int  mdb_core_ensure_indexes(sqlite3 *d);
int  mdb_core_sp_begin(sqlite3 *d, const char *name, int *owns);
int  mdb_core_sp_commit(sqlite3 *d, const char *name, int owns);
void mdb_core_sp_abort(sqlite3 *d, const char *name, int owns);

int  mdb_core_sd_begin(void);
void mdb_core_sd_end(void);
int  mdb_core_sd_write_begin(void);
void mdb_core_sd_write_end(void);

#endif
