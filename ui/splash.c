/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#include "screens.h"
#include "splash.h"
#include "theme.h"
#include "theme_kit.h"
#include "bootstate.h"
#include "splash_miku.h"
#include <stdio.h>
#include <string.h>

#define SP_CYCLE_MS 720
#define SP_FADE_MS  250
#define SP_POLL_MS  50

static struct {
    lv_obj_t *root;
    lv_obj_t *anim;
    lv_timer_t *poll;
    int frames;
    int fading;
    int ready;
    uint32_t t0;
} g_sp;

static void splash_drawn_cb(lv_event_t *e){ (void)e; g_sp.frames++; }

static void splash_done(void){
    lv_display_remove_event_cb_with_user_data(lv_display_get_default(), splash_drawn_cb, NULL);
    fprintf(stderr, "splash: %d frames drawn in %u ms\n", g_sp.frames, (unsigned)lv_tick_elaps(g_sp.t0));
    if(g_sp.poll){ lv_timer_delete(g_sp.poll); g_sp.poll = NULL; }
    if(g_sp.root){ lv_obj_delete(g_sp.root); g_sp.root = NULL; }
    memset(&g_sp, 0, sizeof g_sp);
}

static void splash_fade_cb(void *var, int32_t v){
    (void)var;
    if(g_sp.root) lv_obj_set_style_opa(g_sp.root, (lv_opa_t)v, 0);
}

static void splash_fade_done(lv_anim_t *a){
    (void)a;
    splash_done();
}

static void splash_poll_cb(lv_timer_t *t){
    (void)t;
    if(!g_sp.root || g_sp.fading) return;
    if(!splash_should_fade(lv_tick_elaps(g_sp.t0), g_sp.ready, bootstate_starting())) return;
    g_sp.fading = 1;
    if(g_sp.poll){ lv_timer_delete(g_sp.poll); g_sp.poll = NULL; }
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, g_sp.root);
    lv_anim_set_values(&a, LV_OPA_COVER, LV_OPA_TRANSP);
    lv_anim_set_duration(&a, SP_FADE_MS);
    lv_anim_set_exec_cb(&a, splash_fade_cb);
    lv_anim_set_completed_cb(&a, splash_fade_done);
    lv_anim_start(&a);
}

void splash_ready(void){ g_sp.ready = 1; }

int splash_active(void){ return g_sp.root != NULL; }

void splash_start(void){
    if(g_sp.root) return;
    g_sp.root = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(g_sp.root);
    kit_keep(g_sp.root);
    lv_obj_set_size(g_sp.root, 360, 360);
    lv_obj_center(g_sp.root);
    lv_obj_set_style_radius(g_sp.root, 0, 0);
    lv_obj_set_style_bg_color(g_sp.root, TC(SCRIM), 0);
    lv_obj_set_style_bg_opa(g_sp.root, LV_OPA_COVER, 0);
    lv_obj_remove_flag(g_sp.root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_sp.root, LV_OBJ_FLAG_CLICKABLE);

    g_sp.anim = lv_animimg_create(g_sp.root);
    kit_keep(g_sp.anim);
    lv_obj_set_style_bg_opa(g_sp.anim, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(g_sp.anim, 0, 0);
    lv_obj_center(g_sp.anim);
    lv_animimg_set_src(g_sp.anim, (const void **)splash_miku_frames, SPLASH_MIKU_FRAMES);
    lv_animimg_set_duration(g_sp.anim, SP_CYCLE_MS);
    lv_animimg_set_repeat_count(g_sp.anim, LV_ANIM_REPEAT_INFINITE);
    lv_animimg_start(g_sp.anim);

    g_sp.t0 = lv_tick_get();
    lv_display_add_event_cb(lv_display_get_default(), splash_drawn_cb, LV_EVENT_RENDER_READY, NULL);
    g_sp.poll = lv_timer_create(splash_poll_cb, SP_POLL_MS, NULL);
}
