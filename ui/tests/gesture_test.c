/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#include <stdio.h>
#include <string.h>
#include "gesture.h"

static int fails = 0;
#define CHECK(c,m) do{ if(!(c)){ printf("  FAIL: %s\n", m); fails++; } }while(0)

static gesture_t g;
static int scroller_a;
static int scroller_library;

static void start(void){ memset(&g, 0, sizeof g); }

static void ctx_at(gest_ctx_t *c, int screen, int x, int y, uint32_t now){
    memset(c, 0, sizeof *c);
    c->screen = screen;
    c->x = x;
    c->y = y;
    c->now_ms = now;
    c->swipe_thresh = 60;
}

static void ctx_scroller(gest_ctx_t *c, int library){
    c->scroller = library ? &scroller_library : &scroller_a;
    c->scroller_is_library = library;
    c->scroll_top = 100;
    c->scroll_bottom = 100;
}

static void edge_back_accepts_and_menus_block(void){
    gest_ctx_t c; gest_result_t r;

    start();
    ctx_at(&c, GEST_SCR_HOME, 30, 300, 1000);
    gesture_press(&g, &c, &r);
    CHECK(r.action == GEST_NONE, "edge back: home press is not a rim gesture");
    ctx_at(&c, GEST_SCR_HOME, 130, 300, 1100);
    CHECK(gesture_release_seek(&g, &c) == 0, "edge back: home release does not seek");
    gesture_release(&g, &c, 0, &r);
    CHECK(r.action == GEST_BACK, "edge back: left-edge swipe on home goes back");

    start();
    ctx_at(&c, GEST_SCR_LIBRARY, 30, 300, 1000);
    gesture_press(&g, &c, &r);
    ctx_at(&c, GEST_SCR_LIBRARY, 130, 300, 1200);
    gesture_release(&g, &c, 0, &r);
    CHECK(r.action == GEST_BACK, "edge back: library left-edge swipe goes back");

    start();
    ctx_at(&c, GEST_SCR_LIBRARY, 130, 300, 1000);
    gesture_press(&g, &c, &r);
    ctx_at(&c, GEST_SCR_LIBRARY, 30, 300, 1100);
    gesture_release(&g, &c, 0, &r);
    CHECK(r.action == GEST_NONE, "edge back: right-to-left swipe on library is ignored");

    start();
    ctx_at(&c, GEST_SCR_HOME, 30, 300, 1000);
    c.keyboard_active = 1;
    gesture_press(&g, &c, &r);
    CHECK(r.action == GEST_NONE, "edge back: keyboard owns the press");

    start();
    ctx_at(&c, GEST_SCR_HOME, 30, 300, 1000);
    c.sleep_overlay = 1;
    gesture_press(&g, &c, &r);
    ctx_at(&c, GEST_SCR_HOME, 130, 300, 1100);
    gesture_release(&g, &c, 0, &r);
    CHECK(r.action == GEST_NONE, "edge back: an open overlay owns the gesture");
}

static void album_wall_drag_and_edge(void){
    gest_ctx_t c; gest_result_t r;

    start();
    ctx_at(&c, GEST_SCR_ALBUMWALL, 200, 200, 1000);
    gesture_press(&g, &c, &r);
    CHECK(r.action == GEST_ALBUM_DRAG_BEGIN, "album wall: off-ring press begins the drag");
    ctx_at(&c, GEST_SCR_ALBUMWALL, 260, 200, 1100);
    gesture_move(&g, &c, &r);
    CHECK(!r.consumed, "album wall: horizontal move is left to the wall drag");
    ctx_at(&c, GEST_SCR_ALBUMWALL, 260, 200, 1200);
    gesture_release(&g, &c, 0, &r);
    CHECK(r.action == GEST_ALBUM_DRAG, "album wall: horizontal drag settles as a wall drag");

    start();
    ctx_at(&c, GEST_SCR_ALBUMWALL, 200, 100, 1000);
    gesture_press(&g, &c, &r);
    CHECK(r.action == GEST_ALBUM_DRAG_BEGIN, "album wall: vertical start begins the drag");
    ctx_at(&c, GEST_SCR_ALBUMWALL, 205, 180, 1100);
    gesture_release(&g, &c, 0, &r);
    CHECK(r.action == GEST_ALBUM_DRAG, "album wall: vertical move is not an edge back");

    start();
    ctx_at(&c, GEST_SCR_ALBUMWALL, 30, 200, 1000);
    gesture_press(&g, &c, &r);
    CHECK(r.action == GEST_RIM_PRESS, "album wall: ring press claims the rim first");
    ctx_at(&c, GEST_SCR_ALBUMWALL, 130, 200, 1100);
    gesture_release(&g, &c, 0, &r);
    CHECK(r.action == GEST_ALBUM_BACK, "album wall: edge swipe cancels the drag and goes back");

    start();
    ctx_at(&c, GEST_SCR_ALBUMWALL, 180, 20, 1000);
    ctx_scroller(&c, 0);
    gesture_press(&g, &c, &r);
    CHECK(r.action == GEST_RIM_PRESS, "album wall: ring press is a rim candidate");
    ctx_at(&c, GEST_SCR_ALBUMWALL, 230, 40, 1100);
    gesture_move(&g, &c, &r);
    CHECK(r.action == GEST_RIM_COMMIT, "album wall: tangential move commits the rim");
    ctx_at(&c, GEST_SCR_ALBUMWALL, 250, 60, 1200);
    gesture_move(&g, &c, &r);
    CHECK(r.action == GEST_RIM_ALBUM_SCROLL, "album wall: committed rim scrolls the wall");
    CHECK(r.album_rel > 0.27f && r.album_rel < 0.29f, "album wall: rim angular step maps to album units");
}

static void rim_candidate_commit_and_reject(void){
    gest_ctx_t c; gest_result_t r;

    start();
    ctx_at(&c, GEST_SCR_LIBRARY, 180, 20, 1000);
    ctx_scroller(&c, 1);
    gesture_press(&g, &c, &r);
    CHECK(r.action == GEST_RIM_PRESS, "rim: in-band library press starts a candidate");
    CHECK(r.stop_anim == 1 && r.target == &scroller_library, "rim: candidate stops the existing animation");

    ctx_at(&c, GEST_SCR_LIBRARY, 180, 10, 1100);
    ctx_scroller(&c, 1);
    gesture_move(&g, &c, &r);
    CHECK(!r.consumed, "rim: radial move is rejected");

    ctx_at(&c, GEST_SCR_LIBRARY, 230, 40, 1200);
    ctx_scroller(&c, 1);
    gesture_move(&g, &c, &r);
    CHECK(r.action == GEST_RIM_COMMIT, "rim: tangential move commits ownership");
    CHECK(r.wait_release == 1, "rim: commit waits for the finger release");
    CHECK(r.cancel_jump == 1, "rim: library commit cancels the letter jump");
    CHECK(r.scroll_to_current == 1 && r.target == &scroller_library, "rim: commit pins the scroller");

    ctx_at(&c, GEST_SCR_LIBRARY, 250, 60, 1300);
    ctx_scroller(&c, 1);
    gesture_move(&g, &c, &r);
    CHECK(r.action == GEST_RIM_SCROLL, "rim: owned move scrolls the list");
    CHECK(r.scroll_by == -48, "rim: tangential step maps through the 180 px/rad gain");
    CHECK(r.overscroll == 0, "rim: room in both directions means no overscroll");
    CHECK(r.library_letter_tick == 1, "rim: library scroll ticks the letter");

    start();
    ctx_at(&c, GEST_SCR_LIBRARY, 180, 20, 1000);
    ctx_scroller(&c, 1);
    gesture_press(&g, &c, &r);
    ctx_at(&c, GEST_SCR_LIBRARY, 180, 10, 1100);
    ctx_scroller(&c, 1);
    CHECK(!gesture_release_seek(&g, &c), "rim: unclaimed candidate does not seek");
    c.scroll_top = -17;
    gesture_release(&g, &c, 0, &r);
    CHECK(r.action != GEST_RIM_SPRING, "rim: candidate release is not an owned release");
}

static void rim_overscroll_and_spring(void){
    gest_ctx_t c; gest_result_t r;

    start();
    ctx_at(&c, GEST_SCR_LIBRARY, 180, 20, 1000);
    ctx_scroller(&c, 1);
    gesture_press(&g, &c, &r);
    ctx_at(&c, GEST_SCR_LIBRARY, 300, 120, 1100);
    ctx_scroller(&c, 1);
    gesture_move(&g, &c, &r);
    CHECK(r.action == GEST_RIM_COMMIT, "overscroll: negative-angle commit");
    ctx_at(&c, GEST_SCR_LIBRARY, 313, 163, 1110);
    ctx_scroller(&c, 1);
    c.scroll_top = 0;
    c.scroll_bottom = 0;
    gesture_move(&g, &c, &r);
    CHECK(r.scroll_by == 0, "overscroll: no in-bounds room");
    CHECK(r.overscroll == -34, "overscroll: downward overscroll clamps at 34");
    ctx_at(&c, GEST_SCR_LIBRARY, 313, 163, 1200);
    ctx_scroller(&c, 1);
    c.scroll_top = -17;
    gesture_release(&g, &c, 0, &r);
    CHECK(r.action == GEST_RIM_SPRING, "spring: owned release springs back");
    CHECK(r.spring_dy == -17, "spring: negative top becomes the spring target");

    start();
    ctx_at(&c, GEST_SCR_LIBRARY, 20, 180, 1000);
    ctx_scroller(&c, 1);
    gesture_press(&g, &c, &r);
    ctx_at(&c, GEST_SCR_LIBRARY, 120, 300, 1100);
    ctx_scroller(&c, 1);
    gesture_move(&g, &c, &r);
    CHECK(r.action == GEST_RIM_COMMIT, "overscroll: positive-angle commit");
    ctx_at(&c, GEST_SCR_LIBRARY, 141, 297, 1110);
    ctx_scroller(&c, 1);
    c.scroll_top = 0;
    c.scroll_bottom = 0;
    gesture_move(&g, &c, &r);
    CHECK(r.overscroll == 34, "overscroll: upward overscroll clamps at 34");
    ctx_at(&c, GEST_SCR_LIBRARY, 141, 297, 1200);
    ctx_scroller(&c, 1);
    c.scroll_bottom = -9;
    gesture_release(&g, &c, 0, &r);
    CHECK(r.spring_dy == 9, "spring: negative bottom becomes the spring target");
}

static void now_playing_cover_seek_nav(void){
    gest_ctx_t c; gest_result_t r;

    start();
    ctx_at(&c, GEST_SCR_NOWPLAYING, 180, 180, 1000);
    c.cover_hit = 1;
    gesture_press(&g, &c, &r);
    CHECK(r.action == GEST_NP_COVER_TAP, "now playing: cover press is a cover tap");
    ctx_at(&c, GEST_SCR_NOWPLAYING, 183, 182, 1100);
    CHECK(gesture_release_seek(&g, &c) == 0, "now playing: cover tap never seeks");
    gesture_release(&g, &c, 0, &r);
    CHECK(r.action == GEST_NONE, "now playing: small cover movement stays with LVGL");

    start();
    ctx_at(&c, GEST_SCR_NOWPLAYING, 200, 300, 1000);
    gesture_press(&g, &c, &r);
    CHECK(r.action == GEST_NP_SEEK_PRESS, "now playing: off-cover press starts a seek candidate");
    ctx_at(&c, GEST_SCR_NOWPLAYING, 300, 300, 1100);
    CHECK(gesture_release_seek(&g, &c) == 1, "now playing: release asks the adapter to seek");
    gesture_release(&g, &c, 1, &r);
    CHECK(r.action == GEST_NONE, "now playing: a consumed seek ends the gesture");

    start();
    ctx_at(&c, GEST_SCR_NOWPLAYING, 200, 300, 1000);
    gesture_press(&g, &c, &r);
    ctx_at(&c, GEST_SCR_NOWPLAYING, 300, 300, 1100);
    gesture_release(&g, &c, 0, &r);
    CHECK(r.action == GEST_BACK, "now playing: right swipe without a seek goes back");

    start();
    ctx_at(&c, GEST_SCR_NOWPLAYING, 300, 300, 1000);
    gesture_press(&g, &c, &r);
    ctx_at(&c, GEST_SCR_NOWPLAYING, 200, 300, 1100);
    gesture_release(&g, &c, 0, &r);
    CHECK(r.action == GEST_NP_HUB, "now playing: left swipe opens the hub");

    start();
    ctx_at(&c, GEST_SCR_NOWPLAYING, 180, 180, 1000);
    c.fsart_active = 1;
    gesture_press(&g, &c, &r);
    CHECK(r.action == GEST_NONE, "now playing: fullscreen art owns the press");
    ctx_at(&c, GEST_SCR_NOWPLAYING, 210, 180, 1100);
    c.fsart_active = 1;
    gesture_release(&g, &c, 0, &r);
    CHECK(r.action == GEST_FSART_CLOSE, "now playing: a swipe closes fullscreen art");
}

int main(void){
    edge_back_accepts_and_menus_block();
    album_wall_drag_and_edge();
    rim_candidate_commit_and_reject();
    rim_overscroll_and_spring();
    now_playing_cover_seek_nav();
    printf("%s (%d failure%s)\n", fails ? "FAIL" : "PASS", fails, fails == 1 ? "" : "s");
    return fails ? 1 : 0;
}
