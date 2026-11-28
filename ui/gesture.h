/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#ifndef DISKOS_GESTURE_H
#define DISKOS_GESTURE_H

#include <stdint.h>

enum {
    GEST_SCR_OTHER = 0,
    GEST_SCR_HOME,
    GEST_SCR_LIBRARY,
    GEST_SCR_NOWPLAYING,
    GEST_SCR_SAVER,
    GEST_SCR_QUICK,
    GEST_SCR_ALBUMWALL,
};

enum {
    GEST_NONE = 0,
    GEST_SAVER_WAKE,
    GEST_NP_COVER_TAP,
    GEST_NP_SEEK_PRESS,
    GEST_NP_SEEK_MOVE,
    GEST_RIM_PRESS,
    GEST_RIM_COMMIT,
    GEST_RIM_SCROLL,
    GEST_RIM_ALBUM_SCROLL,
    GEST_RIM_SETTLE,
    GEST_RIM_SPRING,
    GEST_ALBUM_DRAG_BEGIN,
    GEST_ALBUM_DRAG,
    GEST_ALBUM_OPEN,
    GEST_ALBUM_PLAY,
    GEST_ALBUM_BACK,
    GEST_QUICK_OPEN,
    GEST_QUICK_CLOSE,
    GEST_APPS_OPEN,
    GEST_NP_HUB,
    GEST_BACK,
    GEST_FSART_CLOSE,
};

typedef struct {
    int screen;
    int x;
    int y;
    uint32_t now_ms;
    int keyboard_active;
    int fsart_active;
    int sleep_overlay;
    int cover_hit;
    int swipe_thresh;
    const void *scroller;
    int scroller_is_library;
    int scroll_top;
    int scroll_bottom;
} gest_ctx_t;

typedef struct {
    int action;
    int consumed;
    int wait_release;
    int stop_anim;
    int cancel_jump;
    int scroll_to_current;
    int library_letter_tick;
    int scroll_by;
    int overscroll;
    int spring_dy;
    float album_rel;
    const void *target;
} gest_result_t;

typedef struct {
    int rim_state;
    int rim_cover;
    int rim_library;
    float rim_last_ang;
    int rim_sx;
    int rim_sy;
    float rim_accum;
    uint32_t rim_last_ms;
    const void *rim_scroller;
    int press_screen;
    int sx;
    int sy;
    uint32_t press_ms;
    int cover_tap;
    int fsart_touch;
    int sleep_touch;
    int woke;
} gesture_t;

void gesture_press(gesture_t *g, const gest_ctx_t *c, gest_result_t *r);
void gesture_move(gesture_t *g, const gest_ctx_t *c, gest_result_t *r);
int  gesture_release_seek(const gesture_t *g, const gest_ctx_t *c);
void gesture_release(gesture_t *g, const gest_ctx_t *c, int seek_consumed, gest_result_t *r);
const void *gesture_scroller(const gesture_t *g);

#endif
