/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

/*
 * The page's Settings → Wi-Fi tab (the fork owner's request, 2026-12-15): serial menu 1, 2 and v (the saved Wi-Fi
 * networks, their priorities and the board's own access point password) and 3, 4 (the OTA login). Admin only
 * (checked by the caller); saved at once and used from the next restart, as in the serial menu. A password is
 * never sent back to the page: GET answers only whether one is set. No I/O here (test/host_wifi_cfg).
 */

#include <stdbool.h>
#include <stddef.h>
#include "app_config.h"
#include "wifi_nets.h"

#define WIFI_CFG_JSON_BYTES 1536   // largest accepted POST body, including the NUL
#define WIFI_CFG_OUT_BYTES  768    // GET /wificfg answer

typedef struct {
    wifi_net_t net[WIFI_NETS_MAX];   /* net[0] is serial menu 1 / 2 (app_config), net[1..4] are wifi_nets 2..5 */
    char ap_pass[APP_CONFIG_PASS_MAX_LEN + 1];
    char ota_user[APP_CONFIG_OTA_USER_MAX_LEN + 1];
    char ota_pass[APP_CONFIG_OTA_PASS_MAX_LEN + 1];
} wifi_cfg_t;

/** Parse {"ssid1":"..","pass1":"..","prio1":5, .., "ap_pass":"..","ota_user":"..","ota_pass":".."} into a copy of
 *  cfg (only the keys present change). A new SSID without its password key is an open network, as in the menu.
 *  False, with why set, on anything malformed or out of range; then cfg is left as it was. */
bool wifi_cfg_apply_json(const char *json, wifi_cfg_t *cfg, char *why, size_t why_size);

/** {"nets":[{"ssid":"..","prio":5,"pass":true},..],"ap_pass":true,"ota_user":"..","ota_pass":true}. Length or -1. */
int wifi_cfg_format(const wifi_cfg_t *cfg, char *out, size_t size);
