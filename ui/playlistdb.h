/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#ifndef PLAYLISTDB_H
#define PLAYLISTDB_H

#include "mdb_core.h"

#define MDB_BOOK_SCOPE_NAME "\x01" "diskos-book"

int  mdb_playlist_sync_registry(void);
int  mdb_playlist_num(void);
int  mdb_playlists(char names[][MDB_STR], long *ids, int cap);
int  mdb_playlists_counted(char names[][MDB_STR], long *ids, int *counts, int cap);
long mdb_playlist_create(const char *name);
int  mdb_playlist_add_song(long pid, const char *path);
int  mdb_playlist_add_song_ex(long pid, const char *path, int *hard_err);
int  mdb_playlist_remove_at(long pid, int position);
int  mdb_song_subtrack(const char *path, int pos_id, int *track, int *is_cue, int *is_iso);
int  mdb_song_subtrack_verified(const char *path, int pos_id, const char *title, int *track, int *is_cue, int *is_iso);
int  mdb_playlist_add_subtrack(long pid, const char *path, int track, int *hard_err);
int  mdb_playlist_add_ids(long pid, const int *ids, int n);
int  mdb_song_multi(const char *path);
int  mdb_playlist_has_subtrack(long pid, const char *path, int track);
int  mdb_playlist_add_group(long pid, const char *col, const char *val);
int  mdb_playlist_has_song(long pid, const char *path);
int  mdb_playlist_rename(long pid, const char *name);
int  mdb_playlist_delete(long pid);
int  mdb_playlist_export(long pid, const char *name, char *outname, int cap);
int  mdb_playlist_songs(long pid, mdb_song_t *out, int cap);
int  mdb_playlist_count(long pid);
int  mdb_import_m3u_dir(const char *dir);
int  mdb_import_m3u_sd(const char *root);

#endif
