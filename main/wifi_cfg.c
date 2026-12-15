/* SPDX-License-Identifier: GPL-3.0-only */
#include "wifi_cfg.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "wifi_select.h"

static void skip(const char **p)
{
    while (**p == ' ' || **p == '\t' || **p == '\r' || **p == '\n') ++*p;
}

static bool take(const char **p, char c)
{
    skip(p);
    if (**p != c) return false;
    ++*p;
    return true;
}

/* A JSON string of printable ASCII; \" \\ and \/ are the only escapes (a Wi-Fi password may hold " or \) */
static bool read_string(const char **p, char *out, size_t size)
{
    if (!take(p, '"')) return false;
    size_t n = 0;
    while (**p && **p != '"') {
        unsigned char c = (unsigned char)*(*p)++;
        if (c == '\\') {
            c = (unsigned char)*(*p)++;
            if (c != '"' && c != '\\' && c != '/') return false;
        }
        if (c < 0x20 || c > 0x7e || n + 1 >= size) return false;
        out[n++] = (char)c;
    }
    if (**p != '"') return false;
    ++*p;
    out[n] = '\0';
    return true;
}

/* The OTA user (serial menu 3): printable, no spaces and no ':' */
static bool ota_user_ok(const char *s)
{
    if (!*s) return false;
    for (; *s; ++s) {
        if (*s < 33 || *s > 126 || *s == ':') return false;
    }
    return true;
}

/* A station Wi-Fi password: "" (open network) or a WPA passphrase of 8..63 characters, or 64 hex digits */
static bool wifi_pass_ok(const char *s)
{
    const size_t len = strlen(s);
    if (len == 0 || (len >= 8 && len <= 63)) return true;
    if (len != 64) return false;
    for (; *s; ++s) {
        if (!isxdigit((unsigned char)*s)) return false;
    }
    return true;
}

bool wifi_cfg_apply_json(const char *json, wifi_cfg_t *cfg, char *why, size_t why_size)
{
    wifi_cfg_t next = *cfg;
    bool pass_given[WIFI_NETS_MAX] = {false};
    bool ssid_changed[WIFI_NETS_MAX] = {false};
    const char *p = json;
    bool ok = false;
    snprintf(why, why_size, "Invalid request");
    if (strlen(json) >= WIFI_CFG_JSON_BYTES || !take(&p, '{')) goto out;
    uint32_t seen = 0;
    if (!take(&p, '}')) {
        do {
            char key[12];
            if (!read_string(&p, key, sizeof(key)) || !take(&p, ':')) goto out;
            // ssidN, passN, prioN (N = 1..5) or one of the three single keys
            int k = -1, n = 0;
            if ((!strncmp(key, "ssid", 4) || !strncmp(key, "pass", 4) || !strncmp(key, "prio", 4)) &&
                key[4] >= '1' && key[4] <= '0' + WIFI_NETS_MAX && !key[5]) {
                n = key[4] - '1';
                k = (key[1] == 's' ? 0 : key[1] == 'a' ? 1 : 2) * WIFI_NETS_MAX + n;
            } else if (!strcmp(key, "ap_pass")) {
                k = 3 * WIFI_NETS_MAX;
            } else if (!strcmp(key, "ota_user")) {
                k = 3 * WIFI_NETS_MAX + 1;
            } else if (!strcmp(key, "ota_pass")) {
                k = 3 * WIFI_NETS_MAX + 2;
            }
            if (k < 0 || (seen & (1u << k))) {
                snprintf(why, why_size, "Unknown or repeated setting: %s", key);
                goto out;
            }
            seen |= 1u << k;
            bool good;
            char text[APP_CONFIG_PASS_MAX_LEN + 1];
            wifi_net_t *net = &next.net[n];
            if (k < WIFI_NETS_MAX) {
                // Network 1 is what the board joins first after a reset to defaults: it cannot be cleared
                good = read_string(&p, text, sizeof(net->ssid)) && (text[0] || n > 0);
                if (good && strcmp(text, net->ssid)) {
                    ssid_changed[n] = true;
                    strcpy(net->ssid, text);
                }
            } else if (k < 2 * WIFI_NETS_MAX) {
                good = read_string(&p, text, sizeof(net->pass)) && wifi_pass_ok(text);
                if (good) strcpy(net->pass, text);
                pass_given[n] = true;
            } else if (k < 3 * WIFI_NETS_MAX) {
                skip(&p);
                good = *p >= '0' + WIFI_SELECT_PRIO_MIN && *p <= '0' + WIFI_SELECT_PRIO_MAX && !isdigit((unsigned char)p[1]);
                if (good) net->prio = (uint8_t)(*p++ - '0');
            } else if (k == 3 * WIFI_NETS_MAX) {
                // "" turns the access point off; otherwise a WPA2 passphrase (never an open access point)
                good = read_string(&p, text, sizeof(next.ap_pass)) && (!text[0] || wifi_select_ap_pass_ok(text));
                if (good) strcpy(next.ap_pass, text);
            } else if (k == 3 * WIFI_NETS_MAX + 1) {
                good = read_string(&p, text, sizeof(next.ota_user)) && ota_user_ok(text);
                if (good) strcpy(next.ota_user, text);
            } else {
                // "" turns OTA off; it can replace the firmware, so at least APP_CONFIG_MIN_SECRET_LEN characters
                good = read_string(&p, text, sizeof(next.ota_pass)) &&
                       (!text[0] || strlen(text) >= APP_CONFIG_MIN_SECRET_LEN);
                if (good) strcpy(next.ota_pass, text);
            }
            memset(text, 0, sizeof(text));
            if (!good) {
                snprintf(why, why_size, "Invalid value for %s", key);
                goto out;
            }
        } while (take(&p, ','));
        if (!take(&p, '}')) goto out;
    }
    skip(&p);
    if (*p) goto out;
    for (int n = 0; n < WIFI_NETS_MAX; n++) {
        // A new network without a password is an open one (serial menu); a cleared slot keeps nothing
        if (ssid_changed[n] && !pass_given[n]) next.net[n].pass[0] = '\0';
        if (!next.net[n].ssid[0]) next.net[n].pass[0] = '\0';
    }
    *cfg = next;
    ok = true;
out:
    memset(&next, 0, sizeof(next));
    return ok;
}

/* A JSON string body: " and \ escaped (the stored text is printable ASCII) */
static int put_string(char *out, size_t size, const char *s)
{
    size_t n = 0;
    for (; *s; ++s) {
        if (*s == '"' || *s == '\\') {
            if (n + 1 < size) out[n] = '\\';
            ++n;
        }
        if (n + 1 < size) out[n] = *s;
        ++n;
    }
    if (size) out[n < size ? n : size - 1] = '\0';
    return (int)n;
}

int wifi_cfg_format(const wifi_cfg_t *cfg, char *out, size_t size)
{
    size_t len = 0;
#define PUT(...) do {                                                                  \
        const int w = snprintf(out + len, len < size ? size - len : 0, __VA_ARGS__);   \
        if (w < 0) return -1;                                                          \
        len += (size_t)w;                                                              \
    } while (0)
#define PUTS(s) do { len += (size_t)put_string(out + (len < size ? len : size), len < size ? size - len : 0, s); } while (0)
    if (!size) return -1;
    PUT("{\"nets\":[");
    for (int n = 0; n < WIFI_NETS_MAX; n++) {
        PUT("%s{\"ssid\":\"", n ? "," : "");
        PUTS(cfg->net[n].ssid);
        PUT("\",\"prio\":%u,\"pass\":%s}", cfg->net[n].prio, cfg->net[n].pass[0] ? "true" : "false");
    }
    PUT("],\"ap_pass\":%s,\"ota_user\":\"", cfg->ap_pass[0] ? "true" : "false");
    PUTS(cfg->ota_user);
    PUT("\",\"ota_pass\":%s}", cfg->ota_pass[0] ? "true" : "false");
#undef PUT
#undef PUTS
    return len < size ? (int)len : -1;
}
