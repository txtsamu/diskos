/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#include "screens.h"
#include "screens_ui.h"
#include "i18n.h"
#include "theme.h"
#include "theme_kit.h"
#include "bootstate.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int ui_label_input_changed(lv_obj_t *obj, const char *txt);
int ui_label_set_changed(lv_obj_t *obj, const char *txt);

LV_FONT_DECLARE(font_weather16)
static lv_font_t s_wfont;





static lv_obj_t *g_clock;
static int g_art_on = 1;
static lv_obj_t *g_clock_sub;
static lv_obj_t *g_home_bg;
static lv_obj_t *g_home_scrim;
static lv_obj_t *g_status;
static lv_obj_t *g_weather;
static lv_obj_t *g_status_arc;
static lv_obj_t *g_np_capsule;
static lv_obj_t *g_np_thumb;
static lv_obj_t *g_np_art_img;
void home_set_art_enabled(int on){ g_art_on = on; if(!on && g_np_art_img) lv_obj_add_flag(g_np_art_img, LV_OBJ_FLAG_HIDDEN); }
static lv_obj_t *g_np_thumb_glyph;
static lv_obj_t *g_np_title;
static lv_obj_t *g_np_artist;
static lv_obj_t *g_np_state;
typedef struct { lv_obj_t *canvas, *ampm, *colon[2]; uint8_t *buf; int y; int drawn; char time[16]; } mclock_t;
static mclock_t g_mc[2];
static lv_timer_t *g_mc_blink;
static int g_mc_phase = 1;
static int g_mc_active = -1;
#define g_mclock (g_mc[0].canvas)
#define MC_CELL 9
#define MC_W   360
#define MC_H   63
static const uint8_t MC_DIGIT[10][7] = {
    {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}, {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}, {0x0E,0x11,0x01,0x02,0x04,0x08,0x1F},
    {0x1F,0x02,0x04,0x02,0x01,0x11,0x0E}, {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}, {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E},
    {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}, {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}, {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E},
    {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C} };
static void mc_block(uint8_t *buf, int px, int cy, uint32_t rgb){
    for(int y = 0; y < MC_CELL - 2; y++) for(int x = 0; x < MC_CELL - 2; x++){
        uint8_t *p = buf + ((cy * MC_CELL + y) * MC_W + px + x) * 4;
        p[0] = rgb & 255; p[1] = rgb >> 8 & 255; p[2] = rgb >> 16 & 255; p[3] = 255;
    }
}
static void mc_draw(mclock_t *m, const char *t, int ampm_w, int *ampm_x){
    if(!m->canvas || !m->buf) return;
    uint8_t *buf = m->buf;
    int d[4], n = 0;
    for(const char *c = t; *c && n < 4; c++) if(*c >= '0' && *c <= '9') d[n++] = *c - '0';
    memset(buf, 0, MC_W * MC_H * 4);
    if(n >= 3){
        int hd = n - 2;
        int width = (hd * 6 + 4 + 2 * 6 - 1) * MC_CELL - 2;
        int lead = 5, trail = 5;
        for(int r = 0; r < 7; r++) for(int col = 0; col < 5; col++){
            if(MC_DIGIT[d[0]][r] >> (4 - col) & 1){ if(col < lead) lead = col; }
            if(MC_DIGIT[d[n - 1]][r] >> (4 - col) & 1){ if(4 - col < trail) trail = 4 - col; }
        }
        int ink = width - (lead + trail) * MC_CELL;
        int group = ink + (ampm_w > 0 ? 6 + ampm_w : 0);
        int x = (MC_W - group) / 2 - lead * MC_CELL;
        if(ampm_x) *ampm_x = x + width - trail * MC_CELL + 6;
        uint32_t fg = theme_rgb(THEME_CLR_TEXT_PRIMARY);
        for(int i = 0; i < n; i++){
            if(i == hd){
                for(int k = 0; k < 2; k++) lv_obj_set_pos(m->colon[k], x, m->y + k * 4 * MC_CELL);
                x += 4 * MC_CELL;
            }
            for(int r = 0; r < 7; r++) for(int col = 0; col < 5; col++)
                if(MC_DIGIT[d[i]][r] >> (4 - col) & 1) mc_block(buf, x + col * MC_CELL, r, fg);
            x += 6 * MC_CELL;
        }
    }
    lv_obj_invalidate(m->canvas);
}
static void mc_blink_cb(lv_timer_t *timer){
    int h = screen_current() == SCR_HOME ? 0 : screen_current() == SCR_SAVER ? 1 : -1;
    if(h != g_mc_active || h < 0 || !g_mc[h].canvas || lv_obj_has_flag(g_mc[h].canvas, LV_OBJ_FLAG_HIDDEN)){
        lv_timer_pause(timer);
        g_mc_active = -1;
        return;
    }
    g_mc_phase = !g_mc_phase;
    for(int k = 0; k < 2; k++){
        if(g_mc_phase) lv_obj_remove_flag(g_mc[h].colon[k], LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(g_mc[h].colon[k], LV_OBJ_FLAG_HIDDEN);
    }
}
void mclock_sync(int backlight_on){
    int h = screen_current() == SCR_HOME ? 0 : screen_current() == SCR_SAVER ? 1 : -1;
    if(!backlight_on || h < 0 || !g_mc[h].canvas ||
       lv_obj_has_flag(g_mc[h].canvas, LV_OBJ_FLAG_HIDDEN)) h = -1;
    if(h < 0){
        if(g_mc_blink) lv_timer_pause(g_mc_blink);
        g_mc_active = -1;
        return;
    }
    if(h == g_mc_active && g_mc_blink && !lv_timer_get_paused(g_mc_blink)) return;
    g_mc_active = h;
    g_mc_phase = 1;
    for(int k = 0; k < 2; k++) lv_obj_remove_flag(g_mc[h].colon[k], LV_OBJ_FLAG_HIDDEN);
    if(g_mc_blink){
        lv_timer_reset(g_mc_blink);
        lv_timer_resume(g_mc_blink);
    }
}
static void mc_colon_new(mclock_t *m, lv_obj_t *parent){
    static const uint8_t xy[5][2] = {{1,0},{0,1},{1,1},{2,1},{1,2}};
    for(int k = 0; k < 2; k++){
        lv_obj_t *group = lv_obj_create(parent);
        lv_obj_remove_style_all(group);
        lv_obj_set_size(group, 3 * MC_CELL, 3 * MC_CELL);
        lv_obj_clear_flag(group, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        m->colon[k] = group;
        for(int i = 0; i < 5; i++){
            lv_obj_t *dot = lv_obj_create(group);
            lv_obj_remove_style_all(dot);
            lv_obj_set_size(dot, MC_CELL - 2, MC_CELL - 2);
            lv_obj_set_pos(dot, xy[i][0] * MC_CELL, xy[i][1] * MC_CELL);
            lv_obj_set_style_bg_color(dot, TC(ACCENT_PRIMARY), 0);
            lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
            lv_obj_clear_flag(dot, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        }
    }
}
int mclock_new(int h, lv_obj_t *parent, int y){
    if(h < 0 || h > 1 || g_mc[h].canvas) return g_mc[h].canvas ? 0 : -1;
    mclock_t *m = &g_mc[h];
    m->buf = calloc(1, MC_W * MC_H * 4);
    if(!m->buf) return -1;
    m->canvas = lv_canvas_create(parent);
    lv_canvas_set_buffer(m->canvas, m->buf, MC_W, MC_H, LV_COLOR_FORMAT_ARGB8888);
    lv_obj_set_pos(m->canvas, 0, y);
    m->y = y;
    mc_colon_new(m, parent);
    if(!g_mc_blink){
        g_mc_blink = lv_timer_create(mc_blink_cb, 500, NULL);
        if(g_mc_blink) lv_timer_pause(g_mc_blink);
    }
    m->ampm = lv_label_create(parent);
    lv_label_set_text(m->ampm, "");
    lv_obj_set_style_text_font(m->ampm, TF(UI_12), 0);
    lv_obj_set_style_text_color(m->ampm, TC(TEXT_SECONDARY), 0);
    return 0;
}
void mclock_set(int h, const char *time_text){
    if(h < 0 || h > 1 || !g_mc[h].canvas) return;
    mclock_t *m = &g_mc[h];
    const char *t = time_text ? time_text : "";
    if(m->drawn && !strcmp(m->time, t)) return;
    m->drawn = strlen(t) < sizeof m->time;
    if(m->drawn) strcpy(m->time, t);
    const char *a = time_text ? strpbrk(time_text, "AaPp") : NULL;
    const char *mer = (a && (a[1] == 'M' || a[1] == 'm')) ? (a[0] == 'A' || a[0] == 'a' ? "AM" : "PM") : "";
    int ax = 0;
    lv_label_set_text(m->ampm, mer);
    lv_obj_update_layout(m->ampm);
    mc_draw(m, time_text ? time_text : "", mer[0] ? lv_obj_get_width(m->ampm) : 0, &ax);
    lv_obj_set_pos(m->ampm, ax, m->y + MC_H - lv_obj_get_height(m->ampm) - 2);
}
void mclock_place(int h, int y, int shown){
    if(h < 0 || h > 1 || !g_mc[h].canvas) return;
    mclock_t *m = &g_mc[h];
    int old_y = m->y;
    m->y = y;
    lv_obj_set_y(m->canvas, y);
    lv_obj_set_y(m->ampm, y + MC_H - lv_obj_get_height(m->ampm) - 2);
    for(int k = 0; k < 2; k++){
        lv_obj_set_y(m->colon[k], lv_obj_get_y(m->colon[k]) + y - old_y);
        if(!shown || !g_mc_phase) lv_obj_add_flag(m->colon[k], LV_OBJ_FLAG_HIDDEN);
        else lv_obj_remove_flag(m->colon[k], LV_OBJ_FLAG_HIDDEN);
    }
    if(shown){ lv_obj_remove_flag(m->canvas, LV_OBJ_FLAG_HIDDEN); lv_obj_remove_flag(m->ampm, LV_OBJ_FLAG_HIDDEN); }
    else     { lv_obj_add_flag(m->canvas, LV_OBJ_FLAG_HIDDEN);    lv_obj_add_flag(m->ampm, LV_OBJ_FLAG_HIDDEN); }
}
#ifdef DISKOS_HOST
int mclock_host_timer_paused(void){ return !g_mc_blink || lv_timer_get_paused(g_mc_blink); }
int mclock_host_phase_get(void){ return g_mc_phase; }
void mclock_host_phase(int on){
    g_mc_phase = !!on;
    for(int h = 0; h < 2; h++) for(int k = 0; k < 2; k++) if(g_mc[h].colon[k]){
        if(on && !lv_obj_has_flag(g_mc[h].canvas, LV_OBJ_FLAG_HIDDEN)) lv_obj_remove_flag(g_mc[h].colon[k], LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(g_mc[h].colon[k], LV_OBJ_FLAG_HIDDEN);
    }
}
#endif
static void something_home(lv_obj_t *root, lv_obj_t *lib_pill, lv_obj_t *search_btn);
static home_settings_click_cb_t g_settings_cb;
static lv_color_t g_accent;
static int g_progress, g_has_track;

#define HOME_TAP_SLOP 16
static void nav_event_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    if (ui_press_travel() > HOME_TAP_SLOP) return;
    screen_show((int)(uintptr_t)lv_event_get_user_data(e));
}

static void weather_event_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    if (ui_press_travel() > HOME_TAP_SLOP) return;
    const char *t = g_weather ? lv_label_get_text(g_weather) : NULL;
    if (t && t[0]) weather_app_open();
}

static void settings_event_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    if (ui_press_travel() > HOME_TAP_SLOP) return;

    if (g_settings_cb) {
        g_settings_cb();
    } else {
        screen_show(SCR_HOME);
    }
}

static void pp_event_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED){
        if(ui_press_travel() > HOME_TAP_SLOP) return;
        if(ui_transport_command(UI_TRANSPORT_PLAYPAUSE) < 0) return;
        if (g_np_state) ui_pp_glyph(g_np_state, ui_pp_icon_playing(ui_is_playing()));
    }
}

static lv_obj_t *make_label(lv_obj_t *parent, const char *text,
                            const lv_font_t *font, lv_color_t color)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, color, 0);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    return label;
}

static lv_obj_t *make_tile(lv_obj_t *parent, int x, int y, int w, const char *symbol,
                           const char *text, lv_event_cb_t cb, void *user_data)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_remove_style_all(btn);
    lv_obj_set_pos(btn, x, y);
    lv_obj_set_size(btn, w, 92);
    lv_obj_set_style_radius(btn, 22, 0);
    lv_obj_set_style_bg_color(btn, TC(SURFACE), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_70, 0);
    lv_obj_set_style_bg_color(btn, TC(SURFACE_PRESSED), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_set_style_border_color(btn, TC(OUTLINE_BRIGHT), 0);
    lv_obj_set_style_border_opa(btn, LV_OPA_10, 0);
    lv_obj_set_style_border_width(btn, 1, 0);
    lv_obj_clear_flag(btn, LV_OBJ_FLAG_SCROLLABLE);
    ui_on(btn, cb, LV_EVENT_CLICKED, user_data, "home.cb", UI_CORE);

    lv_obj_t *ic = make_label(btn, symbol, TF(UI_24),
                              TC(TEXT_PRIMARY));
    lv_obj_set_pos(ic, 0, 18);
    lv_obj_set_width(ic, w);

    lv_obj_t *title = make_label(btn, text, TF(UI_16),
                                 TC(TEXT_PRIMARY));
    lv_obj_set_pos(title, 0, 54);
    lv_obj_set_width(title, w);

    return btn;
}

static lv_obj_t *make_pill(lv_obj_t *parent, int x, int y, int w, int h,
                           const char *symbol, const char *text,
                           lv_event_cb_t cb, void *user_data)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_remove_style_all(btn);
    lv_obj_set_pos(btn, x, y);
    lv_obj_set_size(btn, w, h);
    lv_obj_set_style_radius(btn, h / 2, 0);
    lv_obj_set_style_bg_color(btn, TC(SURFACE), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_70, 0);
    lv_obj_set_style_bg_color(btn, TC(SURFACE_PRESSED), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_set_style_border_color(btn, TC(OUTLINE_BRIGHT), 0);
    lv_obj_set_style_border_opa(btn, LV_OPA_10, 0);
    lv_obj_set_style_border_width(btn, 1, 0);
    lv_obj_clear_flag(btn, LV_OBJ_FLAG_SCROLLABLE);
    ui_on(btn, cb, LV_EVENT_CLICKED, user_data, "home.library", UI_CORE);

    lv_obj_t *ic = lv_label_create(btn);
    lv_label_set_text(ic, symbol);
    lv_obj_set_style_text_font(ic, TF(UI_24), 0);
    lv_obj_set_style_text_color(ic, TC(TEXT_PRIMARY), 0);
    lv_obj_align(ic, LV_ALIGN_LEFT_MID, 30, 0);

    lv_obj_t *title = lv_label_create(btn);
    lv_label_set_text(title, text);
    lv_obj_set_style_text_font(title, TF(UI_18), 0);
    lv_obj_set_style_text_color(title, TC(TEXT_PRIMARY), 0);
    lv_obj_align(title, LV_ALIGN_LEFT_MID, 76, 0);
    return btn;
}

void home_set_settings_click_cb(home_settings_click_cb_t cb)
{
    g_settings_cb = cb;
}

void home_set_clock(const char *time_text, const char *sub_text)
{
    if (ui_label_set_changed(g_clock, time_text ? time_text : "--:--") && theme_kit()->home_clock)
        theme_kit()->home_clock(time_text ? time_text : "--:--");
    if (ui_label_input_changed(g_clock_sub, sub_text)){
        theme_case_text(g_clock_sub, sub_text);
    }
    if (g_mclock) mclock_set(0, time_text);
}

void home_set_weather(const char *text)
{
    if (!g_weather) return;
    const char *t = text ? text : "";
    if ((unsigned char)t[0] == 0xEF && t[1] && t[2]) {
        int32_t room = lv_obj_get_style_width(g_weather, 0);
        if (room > 0 && room != LV_SIZE_CONTENT && !LV_COORD_IS_PCT(room)) {
            room -= lv_obj_get_style_pad_left(g_weather, 0) + lv_obj_get_style_pad_right(g_weather, 0);
            lv_point_t sz;
            lv_text_get_size(&sz, t, lv_obj_get_style_text_font(g_weather, 0),
                             lv_obj_get_style_text_letter_space(g_weather, 0), 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
            if (sz.x > room) { t += 3; while (*t == ' ') t++; }
        }
    }
    if (!strcmp(lv_label_get_text(g_weather), t)) return;
    lv_label_set_text(g_weather, t);
}

void home_set_status(int batt, int charging, int wifi, int bt)
{
    quicksettings_set_battery(batt, charging);
    theme_kits_set_battery(batt, charging);
    if (!g_status) return;
    char buf[80]; char *p = buf; *p = 0;
    if (wifi) { p += sprintf(p, LV_SYMBOL_WIFI "  "); }
    if (bt)   { p += sprintf(p, LV_SYMBOL_BLUETOOTH "  "); }
    const char *bs = batt >= 90 ? LV_SYMBOL_BATTERY_FULL :
                     batt >= 65 ? LV_SYMBOL_BATTERY_3 :
                     batt >= 40 ? LV_SYMBOL_BATTERY_2 :
                     batt >= 15 ? LV_SYMBOL_BATTERY_1 : LV_SYMBOL_BATTERY_EMPTY;
    if (batt >= 0) p += sprintf(p, "%s %d%%", charging ? LV_SYMBOL_CHARGE : bs, batt);
    ui_label_set_changed(g_status, buf);
}

static void np_fit_run(void){
    lv_obj_update_layout(g_np_capsule);
    int32_t h = lv_obj_get_content_height(g_np_capsule);
    int32_t lt = lv_font_get_line_height(lv_obj_get_style_text_font(g_np_title, 0));
    int32_t la = lv_font_get_line_height(lv_obj_get_style_text_font(g_np_artist, 0));
    int32_t gap = lv_obj_get_y(g_np_artist) - lv_obj_get_y(g_np_title);
    if(gap < lt * 3 / 4 || gap > lt + 8) gap = lt;
    const lv_font_t *ft = lv_obj_get_style_text_font(g_np_title, 0), *fa = lv_obj_get_style_text_font(g_np_artist, 0);
    int32_t cap_top = 0;
    lv_font_glyph_dsc_t g;
    if(lv_font_get_glyph_dsc(ft, &g, 'H', 0)) cap_top = (lt - ft->base_line) - (g.ofs_y + g.box_h);
    int32_t a_base = la - fa->base_line;
    int32_t top = (h - (gap + a_base - cap_top)) / 2 - cap_top; if(top < 0) top = 0;
    lv_obj_set_y(g_np_title, top);
    lv_obj_set_y(g_np_artist, top + gap);
    if(lv_obj_get_height(g_np_title) < lt) lv_obj_set_height(g_np_title, lt);
    if(lv_obj_get_height(g_np_artist) < la) lv_obj_set_height(g_np_artist, la);
    lv_obj_t *pp = g_np_state ? lv_obj_get_parent(g_np_state) : NULL;
    if(pp && lv_obj_get_parent(pp) == g_np_capsule && !lv_obj_has_flag(pp, LV_OBJ_FLAG_HIDDEN)){
        int32_t w = lv_obj_get_x(pp) - 8 - lv_obj_get_x(g_np_title);
        if(w > 40){ lv_obj_set_width(g_np_title, w); lv_obj_set_width(g_np_artist, w); }
    }
}
#define NP_GEOM_N 17
static void np_geom(intptr_t g[4][NP_GEOM_N]){
    lv_obj_t *o[4] = { g_np_capsule, g_np_title, g_np_artist, g_np_state ? lv_obj_get_parent(g_np_state) : NULL };
    memset(g, 0, sizeof(intptr_t) * 4 * NP_GEOM_N);
    for(int i = 0; i < 4; i++){
        if(!o[i]) continue;
        intptr_t *v = g[i];
        v[0] = (intptr_t)lv_obj_get_parent(o[i]); v[1] = lv_obj_has_flag(o[i], LV_OBJ_FLAG_HIDDEN);
        v[2] = lv_obj_get_style_x(o[i], 0); v[3] = lv_obj_get_style_y(o[i], 0);
        v[4] = lv_obj_get_style_width(o[i], 0); v[5] = lv_obj_get_style_height(o[i], 0);
        v[6] = lv_obj_get_style_align(o[i], 0);
        v[7] = lv_obj_get_style_pad_left(o[i], 0); v[8] = lv_obj_get_style_pad_right(o[i], 0);
        v[9] = lv_obj_get_style_pad_top(o[i], 0); v[10] = lv_obj_get_style_pad_bottom(o[i], 0);
        v[11] = lv_obj_get_style_border_width(o[i], 0);
        v[12] = lv_obj_get_style_translate_x(o[i], 0); v[13] = lv_obj_get_style_translate_y(o[i], 0);
        v[14] = (intptr_t)lv_obj_get_style_text_font(o[i], 0);
        v[15] = lv_obj_get_style_text_letter_space(o[i], 0); v[16] = lv_obj_get_style_text_line_space(o[i], 0);
    }
}
static int g_np_fit_settled;
static intptr_t g_np_fit_geom[4][NP_GEOM_N];
static void np_fit(int force){
    if(!g_np_capsule || !g_np_title || !g_np_artist) return;
    intptr_t before[4][NP_GEOM_N];
    np_geom(before);
    if(!force && g_np_fit_settled && !memcmp(before, g_np_fit_geom, sizeof before)) return;
    np_fit_run();
    np_geom(g_np_fit_geom);
    g_np_fit_settled = !memcmp(before, g_np_fit_geom, sizeof before);
}
static void np_fit_async(void *p){ (void)p; np_fit(1); }

void home_set_now_playing(const char *title, const char *artist,
                          lv_color_t accent, bool playing)
{
    g_accent = accent;

    int starting = !title && bootstate_starting();
    int changed = ui_label_set_changed(g_np_title, title ? title : tr(starting ? "Starting..." : "Not Playing"));
    changed |= ui_label_set_changed(g_np_artist, artist ? artist : tr(starting ? "Please wait" : "Library"));
    if (g_np_state) ui_pp_glyph(g_np_state, ui_pp_icon_playing(playing));
    np_fit(changed);

    if (g_np_thumb) lv_obj_set_style_bg_color(g_np_thumb, accent, 0);
    if (g_status_arc) lv_obj_set_style_arc_color(g_status_arc, accent, LV_PART_INDICATOR);
}

void home_set_progress(int progress, int have_track){
    g_progress = progress; g_has_track = have_track;
    theme_kit()->home_progress(g_np_capsule, progress, have_track, g_accent);
}

void home_set_accent(lv_color_t accent)
{
    g_accent = accent;
    if (g_np_thumb) lv_obj_set_style_bg_color(g_np_thumb, accent, 0);
    if (g_status_arc) lv_obj_set_style_arc_color(g_status_arc, accent, LV_PART_INDICATOR);
    if(g_np_capsule) theme_kit()->home_progress(g_np_capsule, g_progress, g_has_track, accent);
}

static int g_home_bg_on = 1;
void home_set_backdrop_enabled(int on){ g_home_bg_on = on; if (!on) home_set_backdrop(NULL); }
void home_set_backdrop(const char *src)
{
    if (!g_home_bg || !g_home_scrim) return;
    if (src && g_home_bg_on) {
        lv_image_set_src(g_home_bg, src);
        lv_obj_clear_flag(g_home_bg, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(g_home_scrim, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(g_home_bg, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(g_home_scrim, LV_OBJ_FLAG_HIDDEN);
    }
}

void home_set_art_src(const void *src)
{
    if (!g_np_art_img || !g_np_thumb_glyph) return;
    if (g_mclock || !g_art_on) return;

    if (src) {
        lv_image_set_src(g_np_art_img, src);
        lv_obj_center(g_np_art_img);
        lv_obj_clear_flag(g_np_art_img, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(g_np_thumb_glyph, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(g_np_art_img, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(g_np_thumb_glyph, LV_OBJ_FLAG_HIDDEN);
    }
}

void home_create(lv_obj_t *root)
{
    if (theme_screen_plain(THEME_PLAIN_HOME)) theme_screen_solid(root);
    g_accent = TC(ACCENT_EMPHASIS);

    lv_obj_set_style_bg_color(root, TC(CANVAS), 0);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);

    g_home_bg = lv_image_create(root);
    lv_obj_remove_style_all(g_home_bg);
    lv_obj_set_pos(g_home_bg, 0, 0); lv_obj_set_size(g_home_bg, 360, 360);
    lv_obj_clear_flag(g_home_bg, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(g_home_bg, LV_OBJ_FLAG_HIDDEN);
    g_home_scrim = lv_obj_create(root);
    lv_obj_remove_style_all(g_home_scrim);
    lv_obj_set_pos(g_home_scrim, 0, 0); lv_obj_set_size(g_home_scrim, 360, 360);
    lv_obj_set_style_bg_color(g_home_scrim, TC(IMAGE_TINT), 0);
    lv_obj_set_style_bg_opa(g_home_scrim, LV_OPA_50, 0);
    lv_obj_clear_flag(g_home_scrim, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(g_home_scrim, LV_OBJ_FLAG_HIDDEN);

    g_status_arc = NULL;

    g_status = make_label(root, "", TF(UI_14), TC(TEXT_SECONDARY));
    lv_obj_set_pos(g_status, 0, 18);
    lv_obj_set_width(g_status, 360);

    g_clock = make_label(root, "--:--", TF(CLOCK),
                         TC(TEXT_PRIMARY));
    lv_obj_set_pos(g_clock, 0, 52);
    lv_obj_set_width(g_clock, 360);

    g_clock_sub = make_label(root, "diskOS", TF(UI_14),
                             TC(TEXT_MUTED));
    lv_obj_set_pos(g_clock_sub, 0, 88);
    lv_obj_set_width(g_clock_sub, 360);

    s_wfont = *TF(UI_14);
    s_wfont.fallback = &font_weather16;
    g_weather = make_label(root, "", &s_wfont, TC(TEXT_SECONDARY));
    lv_obj_set_pos(g_weather, 0, 120);
    lv_obj_set_width(g_weather, 360);
    lv_label_set_long_mode(g_weather, LV_LABEL_LONG_DOT);
    lv_obj_add_flag(g_weather, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(g_weather, 12);
    ui_on(g_weather, weather_event_cb, LV_EVENT_CLICKED, NULL, "home.weather", UI_CORE);

    lv_obj_t *sbtn = lv_button_create(root);
    lv_obj_remove_style_all(sbtn);
    lv_obj_set_pos(sbtn, 244, 40);
    lv_obj_set_size(sbtn, 44, 44);
    lv_obj_set_ext_click_area(sbtn, 8);
    lv_obj_set_style_radius(sbtn, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(sbtn, TC(SURFACE_PRESSED), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(sbtn, LV_OPA_COVER, LV_STATE_PRESSED);
    ui_on(sbtn, nav_event_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)SCR_SEARCH, "home.search", UI_CORE);
    lv_obj_t *ring = lv_obj_create(sbtn);
    lv_obj_remove_style_all(ring);
    lv_obj_set_size(ring, 16, 16);
    lv_obj_set_pos(ring, 11, 9);
    lv_obj_set_style_radius(ring, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(ring, 2, 0);
    lv_obj_set_style_border_color(ring, TC(TEXT_SECONDARY), 0);
    lv_obj_t *handle = lv_obj_create(sbtn);
    lv_obj_remove_style_all(handle);
    lv_obj_set_size(handle, 8, 2);
    lv_obj_set_pos(handle, 25, 25);
    lv_obj_set_style_bg_color(handle, TC(TEXT_SECONDARY), 0);
    lv_obj_set_style_bg_opa(handle, LV_OPA_COVER, 0);
    lv_obj_set_style_transform_rotation(handle, 450, 0);
    lv_obj_clear_flag(ring, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(handle, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *lib_pill = make_pill(root, 80, 162, 200, 52, LV_SYMBOL_DIRECTORY, tr("Library"),
              nav_event_cb, (void *)(uintptr_t)SCR_LIBRARY);

    lv_obj_t *hint = make_label(root, LV_SYMBOL_RIGHT, TF(UI_14),
                                TC(TEXT_HINT));
    lv_obj_align(hint, LV_ALIGN_RIGHT_MID, -6, 0);

    g_np_capsule = lv_button_create(root);
    lv_obj_remove_style_all(g_np_capsule);
    lv_obj_set_pos(g_np_capsule, 48, 246);
    lv_obj_set_size(g_np_capsule, 264, 58);
    lv_obj_set_style_radius(g_np_capsule, 29, 0);
    lv_obj_set_style_bg_color(g_np_capsule, TC(SURFACE), 0);
    lv_obj_set_style_bg_opa(g_np_capsule, LV_OPA_80, 0);
    lv_obj_set_style_bg_color(g_np_capsule, TC(SURFACE_PRESSED), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(g_np_capsule, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_set_style_border_color(g_np_capsule, TC(OUTLINE_BRIGHT), 0);
    lv_obj_set_style_border_opa(g_np_capsule, LV_OPA_10, 0);
    lv_obj_set_style_border_width(g_np_capsule, 1, 0);
    lv_obj_clear_flag(g_np_capsule, LV_OBJ_FLAG_SCROLLABLE);
    ui_on(g_np_capsule, nav_event_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)SCR_NOWPLAYING, "home.nowplaying", UI_CORE);

    g_np_thumb = lv_obj_create(g_np_capsule);
    lv_obj_remove_style_all(g_np_thumb);
    lv_obj_set_pos(g_np_thumb, 9, 8);
    lv_obj_set_size(g_np_thumb, 42, 42);
    lv_obj_set_style_radius(g_np_thumb, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_clip_corner(g_np_thumb, true, 0);
    lv_obj_set_style_bg_color(g_np_thumb, g_accent, 0);
    lv_obj_set_style_bg_opa(g_np_thumb, LV_OPA_COVER, 0);
    lv_obj_clear_flag(g_np_thumb, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(g_np_thumb, LV_OBJ_FLAG_CLICKABLE);

    g_np_art_img = lv_image_create(g_np_thumb);
    lv_obj_set_size(g_np_art_img, 42, 42);
    lv_obj_center(g_np_art_img);
    lv_obj_add_flag(g_np_art_img, LV_OBJ_FLAG_HIDDEN);

    g_np_thumb_glyph = make_label(g_np_thumb, LV_SYMBOL_AUDIO, TF(UI_20),
                                  TC(TEXT_PRIMARY));
    lv_obj_center(g_np_thumb_glyph);

    g_np_title = lv_label_create(g_np_capsule);
    lv_label_set_text(g_np_title, tr("Not Playing"));
    lv_label_set_long_mode(g_np_title, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(g_np_title, 62, 10);
    lv_obj_set_size(g_np_title, 148, 20);
    lv_obj_set_style_text_font(g_np_title, TF(USER_16), 0);
    lv_obj_set_style_text_color(g_np_title, TC(TEXT_PRIMARY), 0);

    g_np_artist = lv_label_create(g_np_capsule);
    lv_label_set_text(g_np_artist, tr("Library"));
    lv_label_set_long_mode(g_np_artist, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(g_np_artist, 62, 31);
    lv_obj_set_size(g_np_artist, 148, 18);
    lv_obj_set_style_text_font(g_np_artist, TF(USER_14), 0);
    lv_obj_set_style_text_color(g_np_artist, TC(TEXT_SECONDARY), 0);

    lv_obj_t *pp_btn = lv_button_create(g_np_capsule);
    lv_obj_remove_style_all(pp_btn);
    lv_obj_set_pos(pp_btn, 208, 7);
    lv_obj_set_size(pp_btn, 48, 44);
    lv_obj_set_style_radius(pp_btn, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(pp_btn, TC(RAISED_PRESSED), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(pp_btn, LV_OPA_COVER, LV_STATE_PRESSED);
    ui_on(pp_btn, pp_event_cb, LV_EVENT_CLICKED, NULL, "home.pp", UI_CORE);

    g_np_state = make_label(pp_btn, LV_SYMBOL_PLAY, TF(UI_20),
                            TC(TEXT_PRIMARY));
    lv_obj_center(g_np_state);
    if (theme_trait(THEME_TRAIT_MATRIX_CLOCK)) something_home(root, lib_pill, sbtn);
    if (theme_kit()->home){
        home_parts_t hp = { root, g_status, g_clock, g_clock_sub, g_weather, sbtn, lib_pill, hint, g_np_capsule,
                            g_np_thumb, g_np_art_img, g_np_thumb_glyph, g_np_title, g_np_artist, pp_btn, g_np_state };
        theme_kit()->home(&hp);
    }
    lv_async_call(np_fit_async, NULL);
}

static void something_home(lv_obj_t *root, lv_obj_t *lib_pill, lv_obj_t *search_btn){
    home_set_backdrop_enabled(0);
    if(mclock_new(0, root, 50) == 0)
        lv_obj_add_flag(g_clock, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_pos(g_clock_sub, 0, 124);
    lv_obj_set_style_text_font(g_clock_sub, TF(DATE), 0);
    lv_obj_set_style_text_color(g_clock_sub, TC(TEXT_SECONDARY), 0);
    lv_obj_set_pos(g_weather, 0, 152);
    lv_obj_add_flag(lib_pill, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(search_btn, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_pos(g_np_capsule, 44, 190);
    lv_obj_set_size(g_np_capsule, 272, 64);
    lv_obj_set_style_radius(g_np_capsule, 32, 0);
    lv_obj_set_style_bg_opa(g_np_capsule, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(g_np_capsule, TC(BORDER), 0);
    lv_obj_set_style_border_opa(g_np_capsule, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(g_np_capsule, 1, 0);
    lv_obj_set_pos(g_np_thumb, 12, 10);
    lv_obj_set_size(g_np_thumb, 44, 44);
    lv_obj_set_style_bg_opa(g_np_thumb, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(g_np_thumb, 2, 0);
    lv_obj_set_style_border_color(g_np_thumb, TC(ACCENT_PRIMARY), 0);
    lv_obj_add_flag(g_np_thumb_glyph, LV_OBJ_FLAG_HIDDEN);
    static const int bars[5] = { 8, 14, 20, 14, 8 };
    for(int i = 0; i < 5; i++){
        lv_obj_t *b = lv_obj_create(g_np_thumb);
        lv_obj_remove_style_all(b);
        lv_obj_clear_flag(b, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_size(b, 2, bars[i]);
        lv_obj_align(b, LV_ALIGN_CENTER, (i - 2) * 5, 0);
        lv_obj_set_style_bg_color(b, TC(TEXT_PRIMARY), 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    }
    lv_obj_set_pos(g_np_title, 70, 12); lv_obj_set_size(g_np_title, 142, 22);
    lv_obj_set_pos(g_np_artist, 70, 35); lv_obj_set_size(g_np_artist, 142, 18);
    lv_obj_t *pp = lv_obj_get_parent(g_np_state);
    lv_obj_set_pos(pp, 216, 10); lv_obj_set_size(pp, 44, 44);
    lv_obj_set_style_text_color(g_np_state, TC(ACCENT_PRIMARY), 0);
    static const struct { int dx; int scr; const char *glyph; int icon; const char *act; } RB[2] = {
        { -40, SCR_LIBRARY, LV_SYMBOL_DIRECTORY, 0, "home.library" },
        {  40, SCR_SEARCH,  "\xEF\x80\x82",       1, "home.search" } };
    for(int i = 0; i < 2; i++){
        lv_obj_t *b = lv_button_create(root);
        lv_obj_remove_style_all(b);
        lv_obj_set_size(b, 60, 60);
        lv_obj_align(b, LV_ALIGN_TOP_MID, RB[i].dx, 268);
        lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(b, TC(SURFACE), 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(b, TC(SURFACE_PRESSED), LV_STATE_PRESSED);
        lv_obj_set_style_border_color(b, TC(BORDER_STRONG), 0);
        lv_obj_set_style_border_width(b, 1, 0);
        ui_on(b, nav_event_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)RB[i].scr, RB[i].act, UI_CORE);
        lv_obj_t *ic = make_label(b, RB[i].glyph, RB[i].icon ? TF(ICON_20) : TF(UI_20), TC(TEXT_PRIMARY));
        lv_obj_center(ic);
    }
}
