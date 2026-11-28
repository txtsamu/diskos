/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#include "screens.h"
#include "screens_ui.h"
#include "theme.h"
#include "theme_kit.h"
#include "outroute.h"
#include "session.h"
#include "srcswitch.h"
#include "config.h"
#include "sdio.h"
#include "usbdbg.h"
#include "vbus.h"
#include "fwcaps.h"
#include "i18n.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef struct { const char *name, *sub; } modeinfo_t;
static const modeinfo_t MODES[] = {
    [SRCSWITCH_MODE_LOCAL]        = { "Local Playback",      "Play from the microSD card" },
    [SRCSWITCH_MODE_USB_DAC]      = { "USB DAC",             "Be a DAC for a phone or PC" },
    [SRCSWITCH_MODE_BT_RECEIVING] = { "Bluetooth Receiving", "Play audio sent from a phone" },
    [SRCSWITCH_MODE_USB_STORAGE]  = { "USB Storage",         "Open the card on a computer" },
    [SRCSWITCH_MODE_USB_DEBUG]    = { "USB Debug",           "Shell over the USB cable" },
    [SRCSWITCH_MODE_USB_AUDIO]    = { "USB Audio",           "Play to an external USB DAC" },
};
#define N_MODES ((int)(sizeof(MODES)/sizeof(MODES[0])))
#define ROW_USB_DEBUG SRCSWITCH_MODE_USB_DEBUG
#define ROW_USB_AUDIO SRCSWITCH_MODE_USB_AUDIO

static lv_obj_t *g_check[N_MODES];
static lv_obj_t *g_row[N_MODES];
static lv_obj_t *g_sub[N_MODES];
static lv_obj_t *g_dbg_info;
static lv_obj_t *g_usb_modal;
static lv_obj_t *g_busy_modal;
static lv_obj_t *g_busy_title;
static lv_obj_t *g_busy_lbl;
static lv_timer_t *g_busy_tm;
static uint32_t g_busy_t0;
static uint32_t g_busy_note_t;
static uint32_t g_busy_hold_until;
static int g_busy_from = -1;
static int g_busy_target = -1;
static int g_busy_capture;
static srcswitch_state_t g_busy_note_state;
static char g_busy_msg[96];

static int shown_mode(int src){
    if(usbdbg_state() != USBDBG_OFF) return ROW_USB_DEBUG;
    return (fw_has_usb_audio() && src == SRCSWITCH_MODE_LOCAL && outroute_route() == OUT_USB) ? ROW_USB_AUDIO : src;
}

static void debug_row_refresh(void){
    if(!g_sub[ROW_USB_DEBUG] || !g_dbg_info) return;
    usbdbg_state_t st = usbdbg_state();
    const char *sub = tr(MODES[ROW_USB_DEBUG].sub);
    if(st == USBDBG_STARTING) sub = tr("Starting...");
    else if(st == USBDBG_STOPPING) sub = tr("Stopping...");
    else if(st == USBDBG_ON) sub = usbdbg_host() ? tr("Open /dev/ttyACM0 on the PC") : tr("Plug USB-C into a PC");
    lv_label_set_text(g_sub[ROW_USB_DEBUG], sub);
    if(st != USBDBG_ON){ lv_obj_add_flag(g_dbg_info, LV_OBJ_FLAG_HIDDEN); return; }
    char b[160];
    snprintf(b, sizeof b, "%s\npicocom -b 115200 /dev/ttyACM0\n%s", tr("On the PC:"), tr("Root shell, no password"));
    lv_label_set_text(g_dbg_info, b);
    int was_hidden = lv_obj_has_flag(g_dbg_info, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(g_dbg_info, LV_OBJ_FLAG_HIDDEN);
    if(was_hidden) lv_obj_scroll_to_view(g_dbg_info, LV_ANIM_ON);
}

static void mark_selected_mode(int cur){
    for(int i=0;i<N_MODES;i++){
        if(g_check[i]){ lv_label_set_text(g_check[i], i==cur ? LV_SYMBOL_OK : "");
                        lv_obj_set_style_text_color(g_check[i], ui_current_accent(), 0); }
        if(g_row[i]){
            lv_obj_set_style_border_width(g_row[i], i==cur ? 2 : 0, 0);
            lv_obj_set_style_border_color(g_row[i], ui_current_accent(), 0);
            lv_obj_set_style_bg_color(g_row[i], (i==cur ? TC(SURFACE_SELECTED) : TC(SURFACE)), 0);
        }
    }
}
static void mark_pending(int m);
static void modes_render(void){
    srcswitch_status_t st = srcswitch_status();
    if(st.state != SRCSWITCH_STATE_IDLE){ mark_pending(st.to); return; }
    if(sd_switch_failed()){ mark_selected_mode(-1); return; }
    mark_selected_mode(shown_mode(st.mode));
}
static void busy_modal_sync(void);
static void modes_ui_refresh(void){
    modes_render();
    debug_row_refresh();
    busy_modal_sync();
    setting_detail_refresh();
    setlist_refresh();
}
static uint32_t g_last_switch = 0;

static void mark_pending(int m){
    for(int i=0;i<N_MODES;i++){
        if(g_check[i]){ lv_label_set_text(g_check[i], i==m ? LV_SYMBOL_REFRESH : "");
                        lv_obj_set_style_text_color(g_check[i], ui_current_accent(), 0); }
        if(g_row[i]){
            lv_obj_set_style_border_width(g_row[i], i==m ? 2 : 0, 0);
            lv_obj_set_style_border_color(g_row[i], ui_current_accent(), 0);
            lv_obj_set_style_bg_color(g_row[i], (i==m ? TC(SURFACE_SELECTED) : TC(SURFACE)), 0);
        }
    }
}

static void on_switch_event(srcswitch_event_t ev){
    if(ev == SRCSWITCH_EV_SETTLE_RESTART){ g_last_switch = lv_tick_get(); return; }
    modes_ui_refresh();
}

static void busy_modal_close(void){
    if(g_busy_tm){ lv_timer_delete(g_busy_tm); g_busy_tm = NULL; }
    if(g_busy_modal){ lv_obj_delete_async(g_busy_modal); g_busy_modal = NULL; g_busy_title = NULL; g_busy_lbl = NULL; }
    g_busy_from = -1;
    g_busy_target = -1;
    g_busy_note_t = 0;
    g_busy_note_state = SRCSWITCH_STATE_IDLE;
    g_busy_hold_until = 0;
    g_busy_msg[0] = 0;
}

static const char *busy_leaving_text(int from){
    switch(from){
    case SRCSWITCH_MODE_USB_DAC:      return tr("Leaving USB DAC...");
    case SRCSWITCH_MODE_BT_RECEIVING: return tr("Leaving Bluetooth Receiving...");
    case SRCSWITCH_MODE_USB_STORAGE:  return tr("Leaving USB Storage...");
    case SRCSWITCH_MODE_USB_DEBUG:    return tr("Leaving USB Debug...");
    case SRCSWITCH_MODE_USB_AUDIO:    return tr("Disconnecting USB DAC...");
    default:                          return tr("Leaving current mode...");
    }
}

static const char *busy_entering_text(int from, int to){
    switch(to){
    case SRCSWITCH_MODE_LOCAL:
        if(from == ROW_USB_AUDIO) return tr("Switching to internal DAC...");
        if(from == SRCSWITCH_MODE_USB_STORAGE) return tr("Returning microSD card...");
        return tr("Switching to Local Playback...");
    case SRCSWITCH_MODE_USB_DAC:      return tr("Enabling USB DAC...");
    case SRCSWITCH_MODE_BT_RECEIVING: return tr("Enabling Bluetooth Receiving...");
    case SRCSWITCH_MODE_USB_STORAGE:  return tr("Sharing microSD over USB...");
    case SRCSWITCH_MODE_USB_DEBUG:    return tr("Starting USB Debug...");
    case SRCSWITCH_MODE_USB_AUDIO:    return tr("Powering USB DAC...");
    default:                          return tr("Switching...");
    }
}

static const char *busy_status_text(srcswitch_status_t st){
    if(g_busy_msg[0]) return g_busy_msg;
    if(st.state == SRCSWITCH_STATE_LEAVING) return busy_leaving_text(g_busy_from);
    if(st.state == SRCSWITCH_STATE_WAITING) return tr("Waiting for player...");
    if(g_busy_target == SRCSWITCH_MODE_LOCAL && g_busy_from == ROW_USB_AUDIO && outroute_busy())
        return tr("Disconnecting USB DAC...");
    if(g_busy_target == ROW_USB_AUDIO && outroute_busy())
        return tr("Powering USB DAC...");
    return busy_entering_text(g_busy_from, g_busy_target);
}

int modes_busy_note(const char *msg){
    if(!msg || !msg[0]) return 0;
    if(!g_busy_capture && !g_busy_modal) return 0;
    if(g_busy_modal && g_busy_target >= 0 && g_busy_target < N_MODES &&
       strcmp(msg, srcswitch_switch_msg(g_busy_target)) == 0){
        g_busy_msg[0] = 0;
        g_busy_note_t = 0;
        g_busy_note_state = SRCSWITCH_STATE_IDLE;
        if(g_busy_lbl && lv_obj_is_valid(g_busy_lbl))
            lv_label_set_text(g_busy_lbl, busy_status_text(srcswitch_status()));
        return 1;
    }
    snprintf(g_busy_msg, sizeof g_busy_msg, "%s", tr(msg));
    g_busy_note_t = lv_tick_get();
    if(!g_busy_note_t) g_busy_note_t = 1;
    g_busy_note_state = srcswitch_status().state;
    if(g_busy_lbl && lv_obj_is_valid(g_busy_lbl))
        lv_label_set_text(g_busy_lbl, g_busy_msg);
    return 1;
}

static void busy_modal_sync(void){
    if(!g_busy_modal) return;
    srcswitch_status_t st = srcswitch_status();
    if(g_busy_msg[0] && g_busy_note_state == SRCSWITCH_STATE_LEAVING && st.state != SRCSWITCH_STATE_LEAVING){
        g_busy_msg[0] = 0;
        g_busy_note_t = 0;
        g_busy_note_state = SRCSWITCH_STATE_IDLE;
    }
    int active = st.state != SRCSWITCH_STATE_IDLE || outroute_busy();
    if(!active){
        if(!g_busy_hold_until && g_busy_note_t && lv_tick_elaps(g_busy_note_t) < 400){
            g_busy_hold_until = lv_tick_get() + (st.failed ? 1200u : 500u);
            if(!g_busy_hold_until) g_busy_hold_until = 1;
        }
        if(g_busy_hold_until && (int32_t)(lv_tick_get() - g_busy_hold_until) < 0){
            if(g_busy_lbl && lv_obj_is_valid(g_busy_lbl))
                lv_label_set_text(g_busy_lbl, busy_status_text(st));
            return;
        }
        busy_modal_close();
        modes_render();
        return;
    }
    if(lv_tick_elaps(g_busy_t0) >= 35000){
        busy_modal_close();
        modes_render();
        return;
    }
    if(g_busy_lbl && lv_obj_is_valid(g_busy_lbl))
        lv_label_set_text(g_busy_lbl, busy_status_text(st));
}

static void busy_tm_cb(lv_timer_t *t){
    (void)t;
    busy_modal_sync();
}

static void busy_modal_open(int from, int m){
    char initial[96];
    snprintf(initial, sizeof initial, "%s", g_busy_msg);
    uint32_t note_t = g_busy_note_t;
    busy_modal_close();
    snprintf(g_busy_msg, sizeof g_busy_msg, "%s", initial);
    g_busy_note_t = note_t;
    g_busy_note_state = initial[0] ? srcswitch_status().state : SRCSWITCH_STATE_IDLE;
    g_busy_from = from;
    g_busy_target = m;
    g_busy_t0 = lv_tick_get();
    g_busy_modal = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(g_busy_modal);
    lv_obj_set_size(g_busy_modal, 360, 360);
    lv_obj_center(g_busy_modal);
    lv_obj_set_style_bg_color(g_busy_modal, TC(SCRIM), 0);
    lv_obj_set_style_bg_opa(g_busy_modal, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(g_busy_modal, 36, 0);
    lv_obj_set_style_pad_row(g_busy_modal, 14, 0);
    lv_obj_set_flex_flow(g_busy_modal, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(g_busy_modal, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(g_busy_modal, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_busy_modal, LV_OBJ_FLAG_CLICKABLE);
    kit_keep(g_busy_modal);

    lv_obj_t *sp = lv_spinner_create(g_busy_modal);
    lv_spinner_set_anim_params(sp, 900, 220);
    lv_obj_set_size(sp, 56, 56);
    lv_obj_set_style_arc_color(sp, TC(SURFACE_RAISED), LV_PART_MAIN);
    lv_obj_set_style_arc_width(sp, 5, LV_PART_MAIN);
    lv_obj_set_style_arc_color(sp, ui_current_accent(), LV_PART_INDICATOR);
    lv_obj_set_style_arc_width(sp, 5, LV_PART_INDICATOR);
    kit_keep(sp);

    g_busy_title = lv_label_create(g_busy_modal);
    lv_label_set_text(g_busy_title, (m >= 0 && m < N_MODES) ? tr(MODES[m].name) : tr("Working Mode"));
    lv_label_set_long_mode(g_busy_title, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(g_busy_title, 260);
    lv_obj_set_style_text_align(g_busy_title, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(g_busy_title, TF(UI_16), 0);
    lv_obj_set_style_text_color(g_busy_title, TC(TEXT_PRIMARY), 0);

    g_busy_lbl = lv_label_create(g_busy_modal);
    lv_label_set_text(g_busy_lbl, busy_status_text(srcswitch_status()));
    lv_label_set_long_mode(g_busy_lbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(g_busy_lbl, 256);
    lv_obj_set_style_text_align(g_busy_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(g_busy_lbl, TF(UI_14), 0);
    lv_obj_set_style_text_color(g_busy_lbl, TC(TEXT_MUTED), 0);

    g_busy_tm = lv_timer_create(busy_tm_cb, 150, NULL);
}

static void start_mode_switch(int m){
    int from = shown_mode(session_source_mode());
    g_last_switch = lv_tick_get();
    g_busy_capture = 1;
    g_busy_msg[0] = 0;
    g_busy_note_t = 0;
    int rc = ui_set_source_mode(m);
    g_busy_capture = 0;
    if(rc == 0){
        busy_modal_open(from, m);
        mark_pending(m);
    } else if(g_busy_msg[0]){
        ui_toast(g_busy_msg);
        g_busy_msg[0] = 0;
    }
}

static void usb_modal_close(void){
    if(g_usb_modal){ lv_obj_delete_async(g_usb_modal); g_usb_modal = NULL; }
}

static void usb_modal_cancel_cb(lv_event_t *e){
    if(lv_event_get_code(e) == LV_EVENT_CLICKED) usb_modal_close();
}

static void usb_modal_confirm_cb(lv_event_t *e){
    if(lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    usb_modal_close();
    if(srcswitch_status().state != SRCSWITCH_STATE_IDLE || (g_last_switch && lv_tick_elaps(g_last_switch) < 3000)){ ui_toast("Switching..."); return; }
    if(vbus_external_input() > 0){ ui_toast("Unplug charger or PC first"); return; }
    start_mode_switch(ROW_USB_AUDIO);
}

static void usb_modal_pill(lv_obj_t *card, int x, const char *txt, theme_color_role_t col, lv_event_cb_t cb, const char *action){
    lv_obj_t *b = lv_button_create(card);
    lv_obj_remove_style_all(b);
    lv_obj_set_size(b, 108, 40);
    lv_obj_align(b, LV_ALIGN_BOTTOM_MID, x, -16);
    lv_obj_set_ext_click_area(b, 4);
    lv_obj_set_style_radius(b, 12, 0);
    lv_obj_set_style_bg_color(b, TC(SURFACE_RAISED), 0);
    lv_obj_set_style_bg_color(b, TC(SURFACE_PRESSED), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    ui_on(b, cb, LV_EVENT_CLICKED, NULL, action, UI_CORE);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_font(l, TF(UI_16), 0);
    lv_obj_set_style_text_color(l, theme_color(col), 0);
    lv_obj_center(l);
}

static void usb_audio_confirm_open(void){
    int ext_pwr = vbus_external_input() > 0;
    usb_modal_close();
    g_usb_modal = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(g_usb_modal);
    lv_obj_set_size(g_usb_modal, 360, 360);
    lv_obj_center(g_usb_modal);
    lv_obj_set_style_bg_color(g_usb_modal, TC(SCRIM), 0);
    lv_obj_set_style_bg_opa(g_usb_modal, LV_OPA_70, 0);
    lv_obj_clear_flag(g_usb_modal, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_usb_modal, LV_OBJ_FLAG_CLICKABLE);
    ui_on(g_usb_modal, usb_modal_cancel_cb, LV_EVENT_CLICKED, NULL, "modes.usb_cancel", UI_CORE);

    lv_obj_t *card = lv_obj_create(g_usb_modal);
    lv_obj_remove_style_all(card);
    lv_obj_set_size(card, 276, 196);
    lv_obj_center(card);
    lv_obj_set_style_radius(card, 18, 0);
    lv_obj_set_style_bg_color(card, TC(SURFACE), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *t = lv_label_create(card);
    lv_label_set_text(t, ext_pwr ? tr("USB Audio") : tr("Switch to USB Audio?"));
    lv_obj_set_style_text_font(t, TF(UI_16), 0);
    lv_obj_set_style_text_color(t, TC(TEXT_PRIMARY), 0);
    lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 18);

    lv_obj_t *s = lv_label_create(card);
    lv_label_set_text(s, ext_pwr
        ? tr("A charger or computer is connected. Unplug it and connect your USB DAC first.")
        : tr("Make sure your external USB DAC is connected to the USB-C port. If no DAC is found, diskOS returns to the internal DAC."));
    lv_label_set_long_mode(s, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(s, 240);
    lv_obj_set_style_text_align(s, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(s, TF(UI_14), 0);
    lv_obj_set_style_text_color(s, theme_color(ext_pwr ? THEME_CLR_STATUS_WARNING : THEME_CLR_TEXT_MUTED), 0);
    lv_obj_align(s, LV_ALIGN_TOP_MID, 0, 48);
    lv_obj_update_layout(s);
    int32_t h = 48 + lv_obj_get_height(s) + 16 + 40 + 16;
    if(h < 184) h = 184;
    if(h > 250) h = 250;
    lv_obj_set_height(card, h);
    lv_obj_center(card);

    if(ext_pwr){
        usb_modal_pill(card, 0, tr("OK"), THEME_CLR_ACCENT_EMPHASIS, usb_modal_cancel_cb, "modes.usb_ok");
    } else {
        usb_modal_pill(card, -58, tr("Cancel"), THEME_CLR_TEXT_SECONDARY, usb_modal_cancel_cb, "modes.usb_cancel");
        usb_modal_pill(card,  58, tr("Switch"), THEME_CLR_ACCENT_EMPHASIS, usb_modal_confirm_cb, "modes.usb_confirm");
    }
}

static void row_cb(lv_event_t *e){
    if(lv_event_get_code(e)!=LV_EVENT_CLICKED) return;
    int m = (int)(uintptr_t)lv_event_get_user_data(e);
    if(m == ROW_USB_AUDIO && !fw_has_usb_audio()){ ui_toast("USB Audio needs firmware 2.40 or 2.57"); return; }
    if(srcswitch_status().state != SRCSWITCH_STATE_IDLE || (g_last_switch && lv_tick_elaps(g_last_switch) < 3000)){ ui_toast("Switching..."); return; }
    if(m == ROW_USB_AUDIO && shown_mode(session_source_mode()) != ROW_USB_AUDIO){
        usb_audio_confirm_open();
        return;
    }
    start_mode_switch(m);
}

void modes_open(void){
    usb_modal_close();
    modes_render();
    screen_show(SCR_WORKMODE);
}

void modes_create(lv_obj_t *root){
    outroute_clear_spdif_choice();
    srcswitch_set_listener(on_switch_event);
    lv_obj_set_style_bg_color(root, TC(CANVAS), 0);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);

    ui_header(root, "Working Mode");

    lv_obj_t *col = lv_obj_create(root);
    lv_obj_remove_style_all(col);
    lv_obj_set_size(col, 300, 250); lv_obj_set_pos(col, 30, 76);
    lv_obj_set_style_pad_bottom(col, 44, 0);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(col, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(col, 8, 0);
    lv_obj_set_scroll_dir(col, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(col, LV_SCROLLBAR_MODE_OFF);

    for(int i=0;i<N_MODES;i++){
        lv_obj_t *row = lv_button_create(col);
        g_row[i] = row;
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, 268, 54);
        lv_obj_set_style_radius(row, 14, 0);
        lv_obj_set_style_bg_color(row, TC(SURFACE), 0);
        lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(row, TC(SURFACE_PRESSED), LV_STATE_PRESSED);
        ui_on(row, row_cb, LV_EVENT_CLICKED, (void*)(uintptr_t)i, "modes.row", UI_CORE);

        lv_obj_t *nm = lv_label_create(row);
        lv_label_set_text(nm, tr(MODES[i].name));
        lv_obj_set_pos(nm, 16, 9);
        lv_obj_set_style_text_font(nm, TF(UI_16), 0);
        lv_obj_set_style_text_color(nm, TC(TEXT_PRIMARY), 0);

        lv_obj_t *sb = lv_label_create(row);
        g_sub[i] = sb;
        lv_label_set_text(sb, tr(MODES[i].sub));
        lv_obj_set_pos(sb, 16, 30);
        lv_obj_set_width(sb, 202);
        lv_label_set_long_mode(sb, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_font(sb, TF(UI_12), 0);
        lv_obj_set_style_text_color(sb, TC(TEXT_MUTED), 0);

        g_check[i] = lv_label_create(row);
        lv_label_set_text(g_check[i], "");
        lv_obj_align(g_check[i], LV_ALIGN_RIGHT_MID, -14, 0);
        lv_obj_set_style_text_color(g_check[i], ui_current_accent(), 0);
        lv_obj_set_style_text_font(g_check[i], TF(UI_18), 0);
    }
    lv_obj_move_to_index(g_row[ROW_USB_AUDIO], 1);
    if(!fw_has_usb_audio()) lv_obj_add_flag(g_row[ROW_USB_AUDIO], LV_OBJ_FLAG_HIDDEN);

    g_dbg_info = lv_label_create(col);
    lv_obj_set_width(g_dbg_info, 268);
    lv_label_set_long_mode(g_dbg_info, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_pad_hor(g_dbg_info, 14, 0);
    lv_obj_set_style_text_font(g_dbg_info, TF(UI_12), 0);
    lv_obj_set_style_text_color(g_dbg_info, TC(TEXT_MUTED), 0);
    lv_obj_add_flag(g_dbg_info, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_to_index(g_dbg_info, (int32_t)lv_obj_get_index(g_row[ROW_USB_DEBUG]) + 1);
    modes_render();
    debug_row_refresh();
}
