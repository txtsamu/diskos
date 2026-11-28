/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_WIFI_H
#define DISKOS_WIFI_H
int wifi_connectivity(void);
int wifi_ui_conn_active(void);
int wifi_ui_scan_active(void);
const char *wifi_ui_ssid(void);
void wifi_ui_scan_fill(void);
void wifi_ui_info_refresh(void);
#endif
