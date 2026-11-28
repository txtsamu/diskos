/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#include "gesture.h"
#include <math.h>
#include <string.h>

#define RIM_R_MIN        146
#define RIM_R_MAX        182
#define RIM_REL_R_MIN    122
#define RIM_COMMIT_TANG  22.0f
#define RIM_PX_PER_RAD   180.0f
#define RIM_ALB_PER_RAD  1.5f
#define RIM_MAX_OVER     34
#define RIM_ANG_LIMIT    1.2f
#define BACK_START_MAX_X 64
#define NP_NAV_DIST      95
#define NP_NAV_STRAIGHT  3

enum { RIM_IDLE, RIM_CAND, RIM_OWN };

static void result_reset(gest_result_t *r){ memset(r, 0, sizeof *r); }

static void rim_reset(gesture_t *g){
    g->rim_state = RIM_IDLE;
    g->rim_scroller = NULL;
    g->rim_cover = 0;
    g->rim_library = 0;
}

static int iabs(int v){ return v < 0 ? -v : v; }

static float rim_ang(int x, int y){ return atan2f((float)(y - 180), (float)(x - 180)); }

static float rim_wrap(float d){
    if(d > (float)M_PI) d -= 2.0f * (float)M_PI;
    else if(d < -(float)M_PI) d += 2.0f * (float)M_PI;
    return d;
}

static int touch_lvgl_owned(const gesture_t *g, int adx, int ady){
    int cover_tap_gesture = g->cover_tap && adx < 20 && ady < 20;
    return g->fsart_touch || cover_tap_gesture || g->sleep_touch;
}

void gesture_press(gesture_t *g, const gest_ctx_t *c, gest_result_t *r){
    result_reset(r);
    if(c->keyboard_active) return;
    g->press_screen = c->screen;
    g->sx = c->x;
    g->sy = c->y;
    g->press_ms = c->now_ms;
    g->cover_tap = 0;
    g->fsart_touch = 0;
    g->sleep_touch = 0;
    g->woke = 0;
    rim_reset(g);
    if(c->screen == GEST_SCR_SAVER){
        g->woke = 1;
        r->action = GEST_SAVER_WAKE;
        r->consumed = 1;
        return;
    }
    g->fsart_touch = c->fsart_active;
    g->sleep_touch = c->sleep_overlay;
    if(g->fsart_touch || g->sleep_touch) return;
    if(c->screen == GEST_SCR_NOWPLAYING){
        r->consumed = 1;
        if(c->cover_hit){ g->cover_tap = 1; r->action = GEST_NP_COVER_TAP; }
        else r->action = GEST_NP_SEEK_PRESS;
        return;
    }
    {
        int dx = c->x - 180, dy = c->y - 180;
        float radius = sqrtf((float)(dx * dx + dy * dy));
        int claimed = 0;
        if(radius >= RIM_R_MIN && radius <= RIM_R_MAX){
            if(c->screen == GEST_SCR_ALBUMWALL){
                g->rim_cover = 1;
                g->rim_sx = c->x;
                g->rim_sy = c->y;
                g->rim_last_ang = rim_ang(c->x, c->y);
                g->rim_accum = 0;
                g->rim_last_ms = c->now_ms;
                g->rim_state = RIM_CAND;
                claimed = 1;
            } else if(c->scroller){
                g->rim_scroller = c->scroller;
                g->rim_library = c->scroller_is_library;
                g->rim_sx = c->x;
                g->rim_sy = c->y;
                g->rim_last_ang = rim_ang(c->x, c->y);
                g->rim_accum = 0;
                g->rim_last_ms = c->now_ms;
                g->rim_state = RIM_CAND;
                claimed = 1;
                r->stop_anim = 1;
                r->target = c->scroller;
            }
        }
        if(claimed){ r->action = GEST_RIM_PRESS; r->consumed = 1; return; }
        if(c->screen == GEST_SCR_ALBUMWALL && c->x >= BACK_START_MAX_X){
            r->action = GEST_ALBUM_DRAG_BEGIN;
            r->consumed = 1;
        }
    }
}

void gesture_move(gesture_t *g, const gest_ctx_t *c, gest_result_t *r){
    result_reset(r);
    if(c->screen == GEST_SCR_NOWPLAYING && !c->fsart_active && !g->sleep_touch){
        r->action = GEST_NP_SEEK_MOVE;
        r->consumed = 1;
        return;
    }
    if(g->rim_state == RIM_IDLE) return;
    {
        int rdx = c->x - 180, rdy = c->y - 180;
        float radius = sqrtf((float)(rdx * rdx + rdy * rdy));
        if(radius < 1.0f) radius = 1.0f;
        if(g->rim_state == RIM_CAND){
            int dx = c->x - g->rim_sx, dy = c->y - g->rim_sy;
            float radial = ((float)(dx * rdx) + (float)(dy * rdy)) / radius;
            float tang = fabsf((float)(dx * rdy) - (float)(dy * rdx)) / radius;
            if(tang < RIM_COMMIT_TANG || tang < fabsf(radial)) return;
            if(radius < RIM_REL_R_MIN){ rim_reset(g); return; }
            g->rim_state = RIM_OWN;
            g->rim_last_ang = rim_ang(c->x, c->y);
            g->rim_last_ms = c->now_ms;
            g->rim_accum = 0;
            r->action = GEST_RIM_COMMIT;
            r->consumed = 1;
            r->wait_release = 1;
            r->cancel_jump = g->rim_scroller && g->rim_library;
            r->scroll_to_current = g->rim_scroller != NULL;
            r->target = g->rim_scroller;
            return;
        }
        if(g->rim_cover){
            r->consumed = 1;
            if(c->screen != GEST_SCR_ALBUMWALL) return;
            if(radius < RIM_REL_R_MIN) return;
            {
                float ang = rim_ang(c->x, c->y);
                float d_ang = rim_wrap(ang - g->rim_last_ang);
                g->rim_last_ang = ang;
                g->rim_last_ms = c->now_ms;
                if(d_ang > RIM_ANG_LIMIT || d_ang < -RIM_ANG_LIMIT) return;
                r->action = GEST_RIM_ALBUM_SCROLL;
                r->album_rel = d_ang * RIM_ALB_PER_RAD;
            }
            return;
        }
        r->consumed = 1;
        if(g->rim_scroller != c->scroller) return;
        if(radius < RIM_REL_R_MIN) return;
        {
            float ang = rim_ang(c->x, c->y);
            float d_ang = rim_wrap(ang - g->rim_last_ang);
            g->rim_last_ang = ang;
            uint32_t dt = c->now_ms - g->rim_last_ms;
            g->rim_last_ms = c->now_ms;
            r->library_letter_tick = c->scroller_is_library;
            r->target = g->rim_scroller;
            if(d_ang > RIM_ANG_LIMIT || d_ang < -RIM_ANG_LIMIT) return;
            {
                float omega = dt > 0 ? fabsf(d_ang) / ((float)dt / 1000.0f) : 0.0f;
                float gain = 1.0f + omega / 4.0f;
                if(gain > 6.0f) gain = 6.0f;
                g->rim_accum += d_ang * RIM_PX_PER_RAD * gain;
            }
            {
                int step = (int)g->rim_accum;
                g->rim_accum -= (float)step;
                if(!step) return;
                {
                    int dy = -step;
                    int top = c->scroll_top, bot = c->scroll_bottom;
                    int room_up = top > 0 ? top : 0, room_dn = bot > 0 ? bot : 0;
                    int inb = dy;
                    int excess;
                    if(dy > 0 && inb > room_up) inb = room_up;
                    if(dy < 0 && inb < -room_dn) inb = -room_dn;
                    r->action = GEST_RIM_SCROLL;
                    r->scroll_by = inb;
                    excess = dy - inb;
                    if(excess){
                        int over = excess > 0 ? (top < 0 ? -top : 0) : (bot < 0 ? -bot : 0);
                        int remain = RIM_MAX_OVER - over;
                        if(remain > 0){
                            float damp = 1.0f - (float)over / (float)RIM_MAX_OVER;
                            int add = (int)((float)excess * 0.40f * damp);
                            if(add == 0) add = excess > 0 ? 1 : -1;
                            if(add > remain) add = remain;
                            if(add < -remain) add = -remain;
                            r->overscroll = add;
                        }
                    }
                }
            }
        }
    }
}

int gesture_release_seek(const gesture_t *g, const gest_ctx_t *c){
    int dx = c->x - g->sx, dy = c->y - g->sy;
    int adx = iabs(dx), ady = iabs(dy);
    if(g->woke || g->rim_state == RIM_OWN) return 0;
    if(touch_lvgl_owned(g, adx, ady) || c->fsart_active) return 0;
    return c->screen == GEST_SCR_NOWPLAYING;
}

void gesture_release(gesture_t *g, const gest_ctx_t *c, int seek_consumed, gest_result_t *r){
    result_reset(r);
    if(g->woke){ g->woke = 0; return; }
    if(g->rim_state == RIM_OWN){
        r->consumed = 1;
        if(g->rim_cover){
            r->action = GEST_RIM_SETTLE;
        } else if(g->rim_scroller){
            r->action = GEST_RIM_SPRING;
            r->target = g->rim_scroller;
            if(c->scroll_top < 0) r->spring_dy = c->scroll_top;
            else if(c->scroll_bottom < 0) r->spring_dy = -c->scroll_bottom;
        }
        rim_reset(g);
        return;
    }
    rim_reset(g);
    {
        int dx = c->x - g->sx, dy = c->y - g->sy;
        int adx = iabs(dx), ady = iabs(dy);
        uint32_t dt = c->now_ms - g->press_ms;
        int vert = ady > adx * 2, horiz = adx > ady * 2;
        if(touch_lvgl_owned(g, adx, ady) || c->fsart_active){
            if(g->fsart_touch && (adx >= 20 || ady >= 20)){
                r->action = GEST_FSART_CLOSE;
                r->consumed = 1;
            }
            return;
        }
        if(seek_consumed){ r->consumed = 1; return; }
        if(c->screen == GEST_SCR_QUICK && vert && dy < 0 && ady >= c->swipe_thresh && dt < 700){
            r->action = GEST_QUICK_CLOSE;
        } else if(c->screen != GEST_SCR_QUICK && c->screen != GEST_SCR_SAVER && g->sy < 40 &&
                  vert && dy > 0 && dy >= c->swipe_thresh && dt < 700){
            r->action = GEST_QUICK_OPEN;
        } else if(c->screen == GEST_SCR_NOWPLAYING){
            if(adx >= NP_NAV_DIST && adx > ady * NP_NAV_STRAIGHT && dt < 900)
                r->action = dx < 0 ? GEST_NP_HUB : GEST_BACK;
        } else if(c->screen == GEST_SCR_HOME && horiz && dx < 0 && adx >= c->swipe_thresh && dt < 700){
            r->action = GEST_APPS_OPEN;
        } else if(c->screen == GEST_SCR_ALBUMWALL && g->press_screen == GEST_SCR_ALBUMWALL){
            if(g->sx < BACK_START_MAX_X && horiz && dx > 0 && adx >= c->swipe_thresh && dt < 700){
                r->action = GEST_ALBUM_BACK;
            } else if(adx < 18 && ady < 18 && g->sx >= 100 && g->sx <= 260 &&
                      g->sy >= 76 && g->sy <= 214 && dt < 900){
                r->action = dt >= 500 ? GEST_ALBUM_PLAY : GEST_ALBUM_OPEN;
            } else {
                r->action = GEST_ALBUM_DRAG;
            }
        } else if(horiz && dx > 0 && adx >= c->swipe_thresh && dt < 700 && g->sx < BACK_START_MAX_X){
            r->action = GEST_BACK;
        }
        if(r->action) r->consumed = 1;
    }
}

const void *gesture_scroller(const gesture_t *g){ return g->rim_scroller; }
