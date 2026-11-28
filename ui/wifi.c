/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#include "screens.h"
#include "screens_ui.h"
#include "wifi.h"
#include "wifisup.h"
#include "theme.h"
#include "theme_kit.h"
#include "config.h"
#include "radio.h"
#include "command_spawn.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "ui_round.h"

#define WCLI "/usr/sbin/wpa_cli -i wlan0 "

static lv_obj_t *g_sw, *g_list;
static lv_timer_t *g_scan_timer;
static lv_timer_t *g_conn_timer;
static char g_pending_ssid[64];
static char g_cur_ssid[64];
static lv_obj_t *g_info_list;

static void start_scan(void);
static void scan_fill(void);
static void wifi_info_refresh(void);

static lv_obj_t *g_scan_icon;
static void spin_anim_cb(void *o, int32_t v){ lv_obj_set_style_transform_rotation((lv_obj_t*)o, v, 0); }
static void scan_stop(void){
    if(g_scan_icon){ lv_anim_delete(g_scan_icon, spin_anim_cb); g_scan_icon = NULL; }
}

static char *run_cap_all(const char *cmd, size_t max){
    char *b = malloc(max); if(!b) return NULL;
    command_capture_shell(cmd, b, max, NULL, NULL, 2000);
    return b;
}
static int shell_cap(const char *cmd, char *out, int cap, int timeout_ms){
    size_t len = 0;
    int truncated = 0;
    command_capture_shell(cmd, out, (size_t)cap, &len, &truncated, timeout_ms);
    return (int)len;
}
static int run_cap(const char *cmd, char *out, int cap){ return shell_cap(cmd, out, cap, 1000); }

static int wifi_ssid_field_eq(const char *fld, int flen, const char *ssid){
    char d[64]; int n = wifisup_ssid_decode(fld, flen, d, sizeof d);
    return n >= 0 && (size_t)n == strlen(ssid) && memcmp(d, ssid, (size_t)n) == 0;
}

static int wifi_status(char *ssid, int scap, char *ip, int icap){
    if(ssid && scap > 0) ssid[0] = 0;
    if(ip && icap > 0) ip[0] = 0;
    char buf[2048];
    if(!run_cap(WCLI "status 2>/dev/null", buf, sizeof buf)) return 0;
    int connected = (strstr(buf, "wpa_state=COMPLETED") != NULL);
    char *l = buf;
    while(l && *l){
        if(!strncmp(l, "ssid=", 5)){
            char *e = strchr(l+5, '\n'); int n = e ? (int)(e - (l+5)) : (int)strlen(l+5);
            if(ssid && scap > 0 && wifisup_ssid_decode(l+5, n, ssid, scap) < 0) ssid[0] = 0;
        }
        else if(!strncmp(l, "ip_address=", 11) && ip && icap > 0){
            size_t n = strcspn(l + 11, "\n");
            snprintf(ip, (size_t)icap, "%.*s", (int)n, l + 11);
        }
        l = strchr(l, '\n'); if(l) l++;
    }
    return connected && wifisup_lease_ready(buf);
}

void wifi_init_intent(void){ wifisup_init_intent(); }
void wifi_supervise(void){ wifisup_supervise(); }
int wifi_connectivity(void){ return wifisup_connectivity(); }

static void list_msg(const char *m){
    if(!g_list) return;
    scan_stop();
    lv_obj_clean(g_list);
    lv_obj_set_flex_align(g_list, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *e = lv_label_create(g_list);
    lv_label_set_text(e, m);
    lv_obj_set_style_text_color(e, TC(TEXT_MUTED), 0);
    lv_obj_set_style_text_font(e, TF(UI_14), 0);
}
static void list_msg_scanning(void){
    if(!g_list) return;
    scan_stop();
    lv_obj_clean(g_list);
    lv_obj_set_flex_align(g_list, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *row = lv_obj_create(g_list);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 8, 0);
    lv_obj_t *t = lv_label_create(row);
    lv_label_set_text(t, "Scanning");
    lv_obj_set_style_text_color(t, TC(TEXT_MUTED), 0);
    lv_obj_set_style_text_font(t, TF(UI_14), 0);
    lv_obj_t *ic = lv_label_create(row);
    lv_label_set_text(ic, LV_SYMBOL_REFRESH);
    lv_obj_set_size(ic, 24, 24);
    lv_obj_set_style_text_align(ic, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(ic, TC(TEXT_MUTED), 0);
    lv_obj_set_style_text_font(ic, TF(UI_14), 0);
    g_scan_icon = ic;
    lv_obj_set_style_transform_pivot_x(ic, lv_pct(50), 0);
    lv_obj_set_style_transform_pivot_y(ic, lv_pct(50), 0);
    lv_anim_t a; lv_anim_init(&a); lv_anim_set_var(&a, ic);
    lv_anim_set_exec_cb(&a, spin_anim_cb);
    lv_anim_set_values(&a, 0, 3600); lv_anim_set_time(&a, 900);
    lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
    lv_anim_start(&a);
}

static int get_gateway(char *out, int cap){
    out[0] = 0;
    FILE *f = fopen("/proc/net/route", "r");
    if(!f) return 0;
    char line[256]; int got = 0;
    if(!fgets(line, sizeof line, f)){ fclose(f); return 0; }
    while(fgets(line, sizeof line, f)){
        char iface[32]; unsigned long dest, gw;
        if(sscanf(line, "%31s %lx %lx", iface, &dest, &gw) == 3 && dest == 0 && gw != 0){
            snprintf(out, cap, "%lu.%lu.%lu.%lu",
                     gw & 0xFF, (gw>>8)&0xFF, (gw>>16)&0xFF, (gw>>24)&0xFF);
            got = 1; break;
        }
    }
    fclose(f);
    return got;
}

static void wpa_q(const char *v, char *out, int cap){
    int o = 0;
    #define WQ_PUT(ch) do{ if(o < cap-1) out[o++] = (char)(ch); }while(0)
    WQ_PUT('\'');
    WQ_PUT('"');
    for(; *v && o < cap-8; v++){
        if(*v == '\'') { WQ_PUT('\''); WQ_PUT('\\'); WQ_PUT('\''); WQ_PUT('\''); }
        else WQ_PUT(*v);
    }
    WQ_PUT('"');
    WQ_PUT('\'');
    out[o] = 0;
    #undef WQ_PUT
}
static void wpa_hex(const char *v, char *out, int cap){
    int o = 0;
    for(; *v && o + 2 < cap; v++){ snprintf(out + o, 3, "%02x", (unsigned char)*v); o += 2; }
    out[o] = 0;
}

static uint32_t    g_conn_start;
static char        g_conn_ssid[64];
static int         g_conn_id = -1;

static int wifi_net_temp_disabled(const char *list, int id){
    const char *l = strchr(list, '\n');
    l = l ? l + 1 : "";
    while(*l){
        const char *nl = strchr(l, '\n'); size_t len = nl ? (size_t)(nl - l) : strlen(l);
        char *end; long v = strtol(l, &end, 10);
        if(end != l && *end == '\t' && v == id && (size_t)(end - l) < len){
            const char *f = end;
            int tabs = 0;
            while(f < l + len && tabs < 3){ if(*f == '\t') tabs++; if(tabs < 3) f++; }
            if(tabs == 3){
                f++;
                size_t rest = (size_t)(l + len - f);
                for(size_t i = 0; i + 15 <= rest; i++)
                    if(!strncmp(f + i, "[TEMP-DISABLED]", 15)) return 1;
            }
        }
        if(!nl) break;
        l = nl + 1;
    }
    return 0;
}

static void conn_fail(const char *why){
    lv_timer_del(g_conn_timer); g_conn_timer = NULL;
    wifisup_sanitize_savenets();
    ui_toast(why);
    start_scan();
}
static void conn_poll_cb(lv_timer_t *t){
    (void)t;
    char ss[64], ip[32];
    if(wifi_status(ss, sizeof ss, ip, sizeof ip) && ip[0] && wifisup_net_id() == g_conn_id && !strcmp(ss, g_conn_ssid)){
        lv_timer_del(g_conn_timer); g_conn_timer = NULL;
        snprintf(g_cur_ssid, sizeof g_cur_ssid, "%s", g_conn_ssid);
        wifisup_sanitize_savenets();
        ui_toast("Connected");
        start_scan();
        return;
    }
    char nl[2048]; run_cap(WCLI "list_networks 2>/dev/null", nl, sizeof nl);
    if(wifi_net_temp_disabled(nl, g_conn_id)){ conn_fail("Couldn't connect - check the password"); return; }
    if(lv_tick_elaps(g_conn_start) > 75000)
        conn_fail("Couldn't connect");
}

static int wifi_reply_ok(const char *out){
    return out[0] == 'O' && out[1] == 'K' && (out[2] == 0 || out[2] == '\n' || out[2] == '\r');
}
static int wifi_step(const char *cmd, const char *step){
    char out[64]; run_cap(cmd, out, sizeof out);
    if(wifi_reply_ok(out)) return 0;
    fprintf(stderr, "wifi connect: %s failed (reply '%.20s')\n", step, out);
    return -1;
}
static int wifi_psk_len_ok(const char *key){ size_t n = strlen(key); return n >= 8 && n <= 63; }

static const char *wifi_apply_net(int id, const char *ssid, const char *key){
    char cmd[512], qssid[160], qkey[300];
    wpa_hex(ssid, qssid, sizeof qssid);
    snprintf(cmd, sizeof cmd, WCLI "set_network %d ssid %s 2>/dev/null", id, qssid);
    if(wifi_step(cmd, "set ssid")) return "Couldn't configure Wi-Fi";
    if(key && key[0]){
        wpa_q(key, qkey, sizeof qkey);
        snprintf(cmd, sizeof cmd, WCLI "set_network %d key_mgmt WPA-PSK 2>/dev/null", id);
        if(wifi_step(cmd, "set key_mgmt")) return "Couldn't configure Wi-Fi";
        snprintf(cmd, sizeof cmd, WCLI "set_network %d psk %s 2>/dev/null", id, qkey);
        if(wifi_step(cmd, "set psk")) return "Couldn't set Wi-Fi password";
    } else {
        snprintf(cmd, sizeof cmd, WCLI "set_network %d key_mgmt NONE 2>/dev/null", id);
        if(wifi_step(cmd, "set open")) return "Couldn't configure Wi-Fi";
    }
    snprintf(cmd, sizeof cmd, WCLI "enable_network %d 2>/dev/null", id);
    if(wifi_step(cmd, "enable_network")) return "Couldn't configure Wi-Fi";
    snprintf(cmd, sizeof cmd, WCLI "select_network %d 2>/dev/null", id);
    if(wifi_step(cmd, "select_network")) return "Couldn't connect to Wi-Fi";
    return NULL;
}

static void wifi_connect(const char *ssid, const char *key){
    wifisup_retry_reset();
    char buf[2048];
    if(key && key[0] && !wifi_psk_len_ok(key)){ ui_toast("Password must be 8 to 63 characters"); return; }
    int id = -1;
    run_cap(WCLI "list_networks 2>/dev/null", buf, sizeof buf);
    char *l = strchr(buf, '\n'); if(l) l++;
    while(l && *l){
        char *nl = strchr(l, '\n');
        char *t1 = strchr(l, '\t');
        if(t1 && (!nl || t1 < nl)){
            char *sfld = t1 + 1;
            char *t2 = strchr(sfld, '\t');
            if(t2 && (!nl || t2 < nl) && wifi_ssid_field_eq(sfld, (int)(t2 - sfld), ssid)){
                id = atoi(l); break;
            }
        }
        l = nl ? nl + 1 : NULL;
    }
    if(id < 0){
        char idbuf[32];
        run_cap(WCLI "add_network 2>/dev/null", idbuf, sizeof idbuf);
        char *end = idbuf;
        long nid = strtol(idbuf, &end, 10);
        if(end == idbuf || nid < 0){
            fprintf(stderr, "wifi add_network failed: '%s'\n", idbuf);
            ui_toast("Couldn't add network");
            return;
        }
        id = (int)nid;
    }
    wifisup_intent_bump();
    const char *why = wifi_apply_net(id, ssid, key);
    if(why){ ui_toast(why); return; }
    if(g_conn_timer){ lv_timer_del(g_conn_timer); g_conn_timer = NULL; }
    if(wifisup_run("" WCLI "save_config >/dev/null 2>&1")) fprintf(stderr, "wifi connect: save_config failed\n");
    snprintf(g_conn_ssid, sizeof g_conn_ssid, "%s", ssid);
    g_conn_id = id;
    ui_toast("Connecting...");
    g_conn_start = lv_tick_get();
    g_conn_timer = lv_timer_create(conn_poll_cb, 250, NULL);
}

static void psk_done(const char *text){
    if(text && text[0]) wifi_connect(g_pending_ssid, text);
}

static void info_row(const char *key, const char *val){
    lv_obj_t *r = lv_obj_create(g_info_list);
    lv_obj_remove_style_all(r);
    lv_obj_set_size(r, 250, 40);
    lv_obj_set_style_radius(r, 8, 0);
    lv_obj_set_style_bg_color(r, TC(SURFACE), 0);
    lv_obj_set_style_bg_opa(r, LV_OPA_50, 0);
    lv_obj_clear_flag(r, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *k = lv_label_create(r);
    lv_label_set_text(k, key);
    lv_obj_set_pos(k, 12, 11);
    lv_obj_set_style_text_font(k, TF(UI_14), 0);
    lv_obj_set_style_text_color(k, TC(TEXT_MUTED), 0);
    lv_obj_t *v = lv_label_create(r);
    lv_label_set_text(v, val && val[0] ? val : "-");
    lv_label_set_long_mode(v, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(v, 110, 11); lv_obj_set_size(v, 128, 18);
    lv_obj_set_style_text_align(v, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_style_text_font(v, TF(USER_14), 0);
    lv_obj_set_style_text_color(v, TC(TEXT_PRIMARY), 0);
}
static void info_back_cb(lv_event_t *e){ if(lv_event_get_code(e)==LV_EVENT_CLICKED) screen_back(); }

void wifi_info_create(lv_obj_t *root){
    lv_obj_set_style_bg_color(root, TC(CANVAS), 0);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
    ui_header_cb(root, "Network", info_back_cb);
    g_info_list = lv_obj_create(root);
    lv_obj_remove_style_all(g_info_list);
    lv_obj_set_pos(g_info_list, 55, 84); lv_obj_set_size(g_info_list, 250, 230);
    lv_obj_set_style_pad_bottom(g_info_list, 44, 0);
    lv_obj_set_style_bg_opa(g_info_list, LV_OPA_TRANSP, 0);
    lv_obj_set_style_pad_row(g_info_list, 8, 0);
    lv_obj_set_flex_flow(g_info_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(g_info_list, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scroll_dir(g_info_list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(g_info_list, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_flag(g_info_list, LV_OBJ_FLAG_SCROLL_MOMENTUM);
}

static void info_action_row(const char *label, lv_event_cb_t cb){
    lv_obj_t *r = lv_button_create(g_info_list);
    lv_obj_remove_style_all(r);
    lv_obj_set_size(r, 250, 44);
    lv_obj_set_style_radius(r, 8, 0);
    lv_obj_set_style_bg_color(r, TC(DANGER_SURFACE), 0);
    lv_obj_set_style_bg_opa(r, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(r, TC(DANGER_SURFACE_PRESSED), LV_STATE_PRESSED);
    lv_obj_clear_flag(r, LV_OBJ_FLAG_SCROLLABLE);
    ui_on(r, cb, LV_EVENT_CLICKED, NULL, "wifi.cb", UI_CORE);
    lv_obj_t *t = lv_label_create(r);
    lv_label_set_text(t, label); lv_obj_center(t);
    lv_obj_set_style_text_font(t, TF(UI_14), 0);
    lv_obj_set_style_text_color(t, TC(STATUS_DANGER), 0);
}
static char g_info_ssid[64];
static int wifi_remove_ssid(const char *ssid){
    wifisup_retry_reset();
    if(!wifisup_wpa_ready() || !ssid || !ssid[0]) return 0;
    char buf[4096]; run_cap(WCLI "list_networks 2>/dev/null", buf, sizeof buf);
    char *l = strchr(buf, '\n'); if(l) l++;
    int removed = 0, failed = 0;
    while(l && *l){
        char *nl = strchr(l, '\n');
        char *t1 = strchr(l, '\t');
        if(t1 && (!nl || t1 < nl)){
            char *sfld = t1 + 1;
            char *t2 = strchr(sfld, '\t');
            if(t2 && (!nl || t2 < nl) && wifi_ssid_field_eq(sfld, (int)(t2 - sfld), ssid)){
                int nid = atoi(l);
                char cmd[80]; snprintf(cmd, sizeof cmd, WCLI "remove_network %d 2>/dev/null", nid);
                char out[64]; run_cap(cmd, out, sizeof out);
                if(strstr(out, "OK")) removed = 1; else failed = 1;
            }
        }
        l = nl ? nl + 1 : NULL;
    }
    if(removed){
        char so[64]; run_cap(WCLI "save_config 2>/dev/null", so, sizeof so);
        if(!strstr(so, "OK")) failed = 1;
    }
    return removed && !failed;
}
static void wifi_forget_cb(lv_event_t *e){
    if(lv_event_get_code(e)!=LV_EVENT_CLICKED) return;
    ui_toast(wifi_remove_ssid(g_info_ssid) ? "Network forgotten" : "Couldn't forget network");
    wifi_open();
}
static void wifi_info_refresh(void){
    if(!g_info_list) return;
    lv_obj_clean(g_info_list);
    if(!cfg_get_int("wifi_on", 1)){
        g_info_ssid[0] = 0;
        info_row("Network", ""); info_row("IP Address", "");
        return;
    }
    char ssid[64], ip[32], buf[2048], val[64], gw[32];
    int ready = wifi_status(ssid, sizeof ssid, ip, sizeof ip);
    if(!ready) ip[0] = 0;
    snprintf(g_info_ssid, sizeof g_info_ssid, "%s", ssid);
    info_row("Network", ssid);
    info_row("IP Address", ip);
    if(ready && get_gateway(gw, sizeof gw)) info_row("Router", gw);
    run_cap(WCLI "signal_poll 2>/dev/null", buf, sizeof buf);
    char *p = strstr(buf, "RSSI=");
    if(p){ int r; if(sscanf(p+5, "%d", &r)==1){ snprintf(val,sizeof val,"%d dBm", r); info_row("Signal", val);} }
    run_cap(WCLI "status 2>/dev/null", buf, sizeof buf);
    p = strstr(buf, "key_mgmt=");
    if(p && sscanf(p+9, "%63[^\n]", val)==1){ info_row("Security", strstr(val,"NONE")?"Open":val); }
    p = strstr(buf, "\nfreq=");
    if(p){ int fr; if(sscanf(p+6,"%d",&fr)==1){ snprintf(val,sizeof val,"%d MHz", fr); info_row("Frequency", val);} }
    p = strstr(buf, "bssid=");
    if(p && sscanf(p+6, "%63[^\n]", val)==1){ info_row("BSSID", val); }
    info_action_row("Forget This Network", wifi_forget_cb);
}
void wifi_info_open(void){ wifisup_retry_reset(); wifi_info_refresh(); screen_show(SCR_WIFI_INFO); }
void wifi_ui_info_refresh(void){ wifi_info_refresh(); }

static void row_free_cb(lv_event_t *e){ free(lv_obj_get_user_data(lv_event_get_target(e))); }
static void net_cb(lv_event_t *e){
    if(lv_event_get_code(e)!=LV_EVENT_CLICKED) return;
    lv_obj_t *row = lv_event_get_target(e);
    const char *ssid = (const char*)lv_obj_get_user_data(row);
    intptr_t flags = (intptr_t)lv_event_get_user_data(e);
    int secured   = flags & 1;
    int connected = flags & 2;
    if(!ssid || !ssid[0]) return;
    if(connected){
        wifi_info_open();
    } else if(secured){
        snprintf(g_pending_ssid, sizeof g_pending_ssid, "%s", ssid);
        char prompt[80]; snprintf(prompt, sizeof prompt, "Password for %s", ssid);
        kbinput_open_password(prompt, "", psk_done);
    } else {
        wifi_connect(ssid, NULL);
    }
}

static void add_signal_bars(lv_obj_t *parent, int x, int y, int sig){
    int bars = sig >= -55 ? 4 : sig >= -67 ? 3 : sig >= -78 ? 2 : 1;
    static const int h[4] = {5, 9, 13, 17};
    for(int i=0;i<4;i++){
        lv_obj_t *b = lv_obj_create(parent);
        lv_obj_remove_style_all(b);
        lv_obj_set_size(b, 4, h[i]);
        lv_obj_set_pos(b, x + i*6, y + (17 - h[i]));
        lv_obj_set_style_radius(b, 1, 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(b, (i < bars ? TC(SIGNAL_ACTIVE) : TC(SIGNAL_INACTIVE)), 0);
    }
}

static void add_net_row(const char *ssid, int signal, int secured, int connected){
    lv_obj_t *r = lv_button_create(g_list);
    lv_obj_remove_style_all(r);
    lv_obj_set_size(r, 268, 46);
    lv_obj_set_style_radius(r, 8, 0);
    lv_obj_set_style_bg_color(r, (connected ? TC(CONNECTED_SURFACE) : TC(SURFACE)), 0);
    lv_obj_set_style_bg_opa(r, connected ? LV_OPA_COVER : LV_OPA_50, 0);
    lv_obj_set_style_bg_color(r, TC(SURFACE_PRESSED), LV_STATE_PRESSED);
    lv_obj_clear_flag(r, LV_OBJ_FLAG_SCROLLABLE);
    char *dup = strdup(ssid);
    lv_obj_set_user_data(r, dup);
    intptr_t flags = (secured?1:0) | (connected?2:0);
    ui_on(r, net_cb, LV_EVENT_CLICKED, (void*)flags, "wifi.net", UI_CORE);
    lv_obj_add_event_cb(r, row_free_cb, LV_EVENT_DELETE, NULL);

    int tx = 12;
    if(connected){
        lv_obj_t *ck = lv_label_create(r);
        lv_label_set_text(ck, LV_SYMBOL_OK);
        lv_obj_set_pos(ck, 12, 15);
        lv_obj_set_style_text_font(ck, TF(UI_14), 0);
        lv_obj_set_style_text_color(ck, TC(STATUS_INFO), 0);
        tx = 34;
    }
    lv_obj_t *t = lv_label_create(r);
    lv_label_set_text(t, ssid);
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(t, tx, 13); lv_obj_set_size(t, 190 - tx, 20);
    lv_obj_set_style_text_font(t, TF(USER_16), 0);
    lv_obj_set_style_text_color(t, TC(TEXT_PRIMARY), 0);

    if(secured){
        lv_obj_t *shk = lv_obj_create(r);
        lv_obj_remove_style_all(shk);
        lv_obj_clear_flag(shk, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_size(shk, 8, 8); lv_obj_set_pos(shk, 217, 15);
        lv_obj_set_style_radius(shk, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(shk, 2, 0);
        lv_obj_set_style_border_color(shk, TC(TEXT_MUTED), 0);
        lv_obj_t *body = lv_obj_create(r);
        lv_obj_remove_style_all(body);
        lv_obj_clear_flag(body, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_size(body, 10, 8); lv_obj_set_pos(body, 216, 20);
        lv_obj_set_style_radius(body, 2, 0);
        lv_obj_set_style_bg_color(body, TC(TEXT_MUTED), 0);
        lv_obj_set_style_bg_opa(body, LV_OPA_COVER, 0);
    }
    add_signal_bars(r, 232, 14, signal);
}

struct wnet { char ssid[64]; int sig; int secured; int connected; };
#define WNET_MAX 40

#define WNET_NO_RSSI (-1000)
static int wifi_scan_order(char *buf, const char *cur, int cur_rssi, int cur_secured, struct wnet *out){
    int n = 0;
    char *l = strchr(buf, '\n'); if(l) l++;
    while(l && *l){
        char *nl = strchr(l, '\n');
        if(!nl) break;
        *nl = 0;
        char *f[5] = {0,0,0,0,0}; int nf = 0; char *p = l;
        f[nf++] = p;
        while(nf < 5 && (p = strchr(p, '\t'))){ *p++ = 0; f[nf++] = p; }
        char ssid[64];
        if(nf == 5 && f[4][0] && wifisup_ssid_decode(f[4], (int)strlen(f[4]), ssid, sizeof ssid) > 0){
            int sig = atoi(f[2]), dup = -1;
            for(int i=0;i<n;i++) if(!strcmp(out[i].ssid, ssid)){ dup = i; break; }
            if(dup >= 0){
                if(sig > out[dup].sig) out[dup].sig = sig;
            } else if(n < WNET_MAX){
                snprintf(out[n].ssid, sizeof out[n].ssid, "%s", ssid);
                out[n].sig = sig;
                out[n].secured = (strstr(f[3], "WPA") || strstr(f[3], "PSK") || strstr(f[3], "WEP")) != 0;
                out[n].connected = 0;
                n++;
            }
        }
        l = nl + 1;
    }
    if(!cur || !cur[0]) return n;
    int at = -1;
    for(int i=0;i<n;i++) if(!strcmp(out[i].ssid, cur)){ at = i; break; }
    struct wnet c;
    if(at >= 0){ c = out[at]; memmove(&out[1], &out[0], sizeof(struct wnet) * at); }
    else{
        memset(&c, 0, sizeof c);
        snprintf(c.ssid, sizeof c.ssid, "%s", cur);
        c.sig = (cur_rssi == WNET_NO_RSSI) ? -100 : cur_rssi;
        c.secured = cur_secured;
        if(n >= WNET_MAX) n--;
        memmove(&out[1], &out[0], sizeof(struct wnet) * n);
        n++;
    }
    c.connected = 1;
    out[0] = c;
    return n;
}

static int wifi_parse_rssi(const char *b){
    const char *r = strstr(b, "RSSI=");
    if(!r) return WNET_NO_RSSI;
    r += 5;
    char *end; long v = strtol(r, &end, 10);
    if(end == r || (*end && *end != '\n' && *end != '\r') || v > 0 || v < -200) return WNET_NO_RSSI;
    return (int)v;
}
static int wifi_status_secured(const char *st){
    for(const char *l = st; l && *l; ){
        if(!strncmp(l, "key_mgmt=", 9)){
            const char *k = l + 9;
            return !(!strncmp(k, "NONE", 4) && (k[4] == 0 || k[4] == '\n' || k[4] == '\r'));
        }
        l = strchr(l, '\n'); if(l) l++;
    }
    return 0;
}
static int wifi_cur_rssi(void){
    char b[512];
    if(!run_cap(WCLI "signal_poll 2>/dev/null", b, sizeof b)) return WNET_NO_RSSI;
    return wifi_parse_rssi(b);
}

static void scan_fill(void){
    if(!g_list) return;
    scan_stop();
    lv_obj_clean(g_list);
    lv_obj_set_flex_align(g_list, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    char cs[64], cip[32];
    if(!(wifisup_radio_on() && wifi_status(cs, sizeof cs, cip, sizeof cip))) cs[0]=0;
    snprintf(g_cur_ssid, sizeof g_cur_ssid, "%s", cs);

    char *buf = run_cap_all(WCLI "scan_results 2>/dev/null", 1 << 16);
    if(!buf){ list_msg("Couldn't scan Wi-Fi"); return; }
    struct wnet nets[WNET_MAX];
    int rssi = WNET_NO_RSSI, sec = 0;
    if(g_cur_ssid[0]){
        char st[2048]; run_cap(WCLI "status 2>/dev/null", st, sizeof st);
        sec = wifi_status_secured(st);
        rssi = wifi_cur_rssi();
    }
    int n = wifi_scan_order(buf, g_cur_ssid, rssi, sec, nets);
    free(buf);
    for(int i=0;i<n;i++) add_net_row(nets[i].ssid, nets[i].sig, nets[i].secured, nets[i].connected);
    if(n == 0) list_msg("No networks found");
}

static void scan_timer_cb(lv_timer_t *t){
    (void)t;
    scan_fill();
    if(g_scan_timer){ lv_timer_del(g_scan_timer); g_scan_timer = NULL; }
}
void wifi_ui_scan_fill(void){ scan_fill(); }
int wifi_ui_conn_active(void){ return g_conn_timer != NULL; }
int wifi_ui_scan_active(void){ return g_scan_timer != NULL; }
const char *wifi_ui_ssid(void){ return g_cur_ssid; }
static void start_scan(void){
    wifisup_retry_reset();
    if(!wifisup_radio_on()){ list_msg("Wi-Fi is off"); return; }
    if(wifisup_run("" WCLI "scan >/dev/null 2>&1") != 0){ list_msg("Couldn't scan Wi-Fi"); return; }
    list_msg_scanning();
    if(g_scan_timer) lv_timer_del(g_scan_timer);
    g_scan_timer = lv_timer_create(scan_timer_cb, 2500, NULL);
    lv_timer_set_repeat_count(g_scan_timer, 1);
}

static void wifi_set_intent(int on){ cfg_set_int("wifi_on", on); }
static int  wifi_intent_on(void){ return cfg_get_int("wifi_on", 1); }
static void wifi_radio_start(void){
    wifisup_radio_start();
}
static void wifi_radio_cleanup(void){
    if(g_scan_timer){ lv_timer_del(g_scan_timer); g_scan_timer = NULL; }
    if(g_conn_timer){ lv_timer_del(g_conn_timer); g_conn_timer = NULL; }
    wifisup_step();
}
static void wifi_radio_down(void){ wifisup_radio_down(); }
static void wifi_radio_up_cb(void){ start_scan(); }
static void wifi_radio_timeout_cb(void){ list_msg("Couldn't turn on Wi-Fi"); }
static struct radio g_wifi_radio = {
    .watch = { .env = &radio_lv_env, .interval_ms = 700, .timeout_ms = 8000, .is_up = wifisup_radio_on,
               .on_up = wifi_radio_up_cb, .on_timeout = wifi_radio_timeout_cb },
    .set_intent = wifi_set_intent, .start = wifi_radio_start, .cleanup = wifi_radio_cleanup, .power_down = wifi_radio_down,
    .is_on = wifi_intent_on, .timeout = RADIO_REPORT_ONLY, .toggle_observes = 0,
};
static void sw_cb(lv_event_t *e){
    if(lv_event_get_code(e)!=LV_EVENT_VALUE_CHANGED) return;
    wifisup_retry_reset();
    int on = lv_obj_has_state(g_sw, LV_STATE_CHECKED);
    wifisup_intent_bump();
    if(on){
        radio_on(&g_wifi_radio, 1);
        list_msg("Turning on Wi-Fi...");
    } else {
        radio_off(&g_wifi_radio);
        list_msg("Wi-Fi is off");
    }
}

int wifi_toggle(void){
    wifisup_intent_bump();
    int on = radio_toggle(&g_wifi_radio);
    if(g_sw){ if(on) lv_obj_add_state(g_sw, LV_STATE_CHECKED); else lv_obj_clear_state(g_sw, LV_STATE_CHECKED); }
    return on;
}

static void rescan_cb(lv_event_t *e){ if(lv_event_get_code(e)==LV_EVENT_CLICKED) start_scan(); }
static void back_cb(lv_event_t *e){ if(lv_event_get_code(e)==LV_EVENT_CLICKED) screen_back(); }

void wifi_create(lv_obj_t *root){
    lv_obj_set_style_bg_color(root, TC(CANVAS), 0);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
    ui_header_cb(root, "Wi-Fi", back_cb);

    lv_obj_t *trow = lv_obj_create(root);
    lv_obj_remove_style_all(trow);
    lv_obj_set_pos(trow, 50, 64); lv_obj_set_size(trow, 208, 48);
    lv_obj_set_style_radius(trow, 12, 0);
    lv_obj_set_style_bg_color(trow, TC(SURFACE), 0);
    lv_obj_set_style_bg_opa(trow, LV_OPA_70, 0);
    lv_obj_clear_flag(trow, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *tl = lv_label_create(trow);
    lv_label_set_text(tl, "Wi-Fi");
    lv_obj_set_pos(tl, 16, 14);
    lv_obj_set_style_text_font(tl, TF(UI_16), 0);
    lv_obj_set_style_text_color(tl, TC(TEXT_PRIMARY), 0);

    g_sw = lv_switch_create(trow);
    lv_obj_set_size(g_sw, 46, 24);
    lv_obj_set_ext_click_area(g_sw, 10);
    lv_obj_align(g_sw, LV_ALIGN_RIGHT_MID, -14, 0);
    ui_on(g_sw, sw_cb, LV_EVENT_VALUE_CHANGED, NULL, "wifi.sw.value", UI_CORE);

    lv_obj_t *rb = lv_button_create(root);
    lv_obj_remove_style_all(rb);
    lv_obj_set_pos(rb, 266, 72); lv_obj_set_size(rb, 36, 32);
    lv_obj_set_ext_click_area(rb, 8);
    lv_obj_set_style_radius(rb, 10, 0);
    lv_obj_set_style_bg_color(rb, TC(SURFACE), 0);
    lv_obj_set_style_bg_opa(rb, LV_OPA_70, 0);
    lv_obj_set_style_bg_color(rb, TC(SURFACE_PRESSED), LV_STATE_PRESSED);
    ui_on(rb, rescan_cb, LV_EVENT_CLICKED, NULL, "wifi.rescan", UI_CORE);
    lv_obj_t *rl = lv_label_create(rb);
    lv_label_set_text(rl, LV_SYMBOL_REFRESH);
    lv_obj_set_style_text_font(rl, TF(UI_16), 0);
    lv_obj_set_style_text_color(rl, TC(TEXT_SECONDARY), 0);
    lv_obj_center(rl);

    g_list = lv_obj_create(root);
    lv_obj_remove_style_all(g_list);
    lv_obj_set_pos(g_list, 40, 126); lv_obj_set_size(g_list, 280, UI_LIST_H_FROM(126));
    lv_obj_set_style_pad_bottom(g_list, UI_LIST_PAD_BOTTOM, 0);
    lv_obj_set_style_bg_opa(g_list, LV_OPA_TRANSP, 0);
    lv_obj_set_style_pad_row(g_list, 6, 0);
    lv_obj_set_flex_flow(g_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(g_list, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scroll_dir(g_list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(g_list, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_flag(g_list, LV_OBJ_FLAG_SCROLL_MOMENTUM);
}

void wifi_open(void){
    wifisup_retry_reset();
    if(g_sw){
        if(wifisup_radio_on()) lv_obj_add_state(g_sw, LV_STATE_CHECKED);
        else                lv_obj_clear_state(g_sw, LV_STATE_CHECKED);
    }
    screen_show(SCR_WIFI);
    start_scan();
}
