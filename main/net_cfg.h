/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

/*
 * The settings the page's Settings → Network tab can change (the owner's decision, 2026-12-04): NET rigctl,
 * Yaesu CAT, TCI (each with read-only and its allowed client ranges), the CAT console, Log4OM UDP and the ACC
 * Scope page; since the fork owner's request of 2026-12-15 also every other serial-menu switch: remote TX, the TX
 * and SWR limits (same ranges as the menu), Yaesu CAT full access, TCI transmit, the board log, the COM port as
 * Yaesu CAT and the host name. Wi-Fi and the OTA login are in wifi_cfg.h. A change needs an admin login (checked by
 * the caller; no TX password since 2026-12-10) and takes effect after a restart. No I/O here (test/host_net_cfg).
 */

#include <stdbool.h>
#include <stddef.h>
#include "app_config.h"

#define NET_CFG_JSON_BYTES 1024  // largest accepted POST body, including the NUL
#define NET_CFG_OUT_BYTES  1280  // GET /netcfg answer

/** Parse {"rigctl_on":true, "rigctl_port":4532, ...} into a copy of cfg (only the keys present change).
 *  False, with why set, on anything malformed or out of range; then cfg is left as it was. */
bool net_cfg_apply_json(const char *json, app_config_t *cfg, char *why, size_t why_size);

/** The settings as GET /netcfg returns them (never a password). Length or -1. */
int net_cfg_format(const app_config_t *cfg, char *out, size_t size);
