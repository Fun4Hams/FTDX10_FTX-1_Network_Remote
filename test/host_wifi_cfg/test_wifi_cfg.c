/* SPDX-License-Identifier: GPL-3.0-only */
// Host test: the page's Wi-Fi settings (main/wifi_cfg.c): networks, priorities, the access point and OTA login,
// their ranges, nothing changed on an error, and GET /wificfg never carrying a password.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "wifi_cfg.h"

static wifi_cfg_t base(void)
{
    wifi_cfg_t c;
    memset(&c, 0, sizeof(c));
    strcpy(c.net[0].ssid, "home");
    strcpy(c.net[0].pass, "homepass1");
    for (int n = 0; n < WIFI_NETS_MAX; n++) c.net[n].prio = 5;
    strcpy(c.net[2].ssid, "car");
    strcpy(c.net[2].pass, "carpass12");
    strcpy(c.ota_user, "ota");
    strcpy(c.ota_pass, "ota-secret-123");
    return c;
}

int main(void)
{
    char why[96];
    wifi_cfg_t c = base();
    // A new network 2 with a password with " and \, priorities, network 3 cleared
    assert(wifi_cfg_apply_json("{\"ssid2\":\"field \\\"day\\\"\",\"pass2\":\"a\\\\b\\\"cdefg\",\"prio2\":9,"
                               "\"ssid3\":\"\",\"prio1\":7}", &c, why, sizeof(why)));
    assert(!strcmp(c.net[1].ssid, "field \"day\"") && !strcmp(c.net[1].pass, "a\\b\"cdefg") && c.net[1].prio == 9);
    assert(!c.net[2].ssid[0] && !c.net[2].pass[0] && c.net[0].prio == 7);
    assert(!strcmp(c.net[0].pass, "homepass1"));   // untouched
    // A new SSID without its password: an open network; the same SSID again keeps the password
    assert(wifi_cfg_apply_json("{\"ssid1\":\"home\",\"ssid2\":\"other\"}", &c, why, sizeof(why)));
    assert(!strcmp(c.net[0].pass, "homepass1") && !strcmp(c.net[1].ssid, "other") && !c.net[1].pass[0]);
    // Access point, OTA login; "" turns the access point and OTA off; a 64-hex-digit PSK
    assert(wifi_cfg_apply_json("{\"ap_pass\":\"apsecret\",\"ota_user\":\"admin\",\"ota_pass\":\"0123456789ab\","
                               "\"pass1\":\"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\"}",
                               &c, why, sizeof(why)));
    assert(!strcmp(c.ap_pass, "apsecret") && !strcmp(c.ota_user, "admin") && !strcmp(c.ota_pass, "0123456789ab"));
    assert(strlen(c.net[0].pass) == 64);
    assert(wifi_cfg_apply_json("{\"ap_pass\":\"\",\"ota_pass\":\"\",\"pass1\":\"\"}", &c, why, sizeof(why)));
    assert(!c.ap_pass[0] && !c.ota_pass[0] && !c.net[0].pass[0]);
    // Errors leave the settings as they were
    const wifi_cfg_t before = c;
    const char *bad[] = {
        "{\"ssid1\":\"\"}",                              // network 1 cannot be cleared
        "{\"ssid6\":\"x\"}",
        "{\"ssid0\":\"x\"}",
        "{\"ssid2\":\"123456789012345678901234567890123\"}",   // 33 characters
        "{\"pass1\":\"short\"}",                         // WPA needs 8+
        "{\"pass1\":\"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdeg\"}",
        "{\"prio1\":0}",
        "{\"prio1\":10}",
        "{\"prio1\":\"5\"}",
        "{\"ap_pass\":\"1234567\"}",                     // never an open or weak access point
        "{\"ota_user\":\"a:b\"}",
        "{\"ota_user\":\"\"}",
        "{\"ota_pass\":\"elevenchars\"}",                // 12+ characters
        "{\"web_pass\":\"x\"}",
        "{\"ssid2\":\"a\\u0041\"}",
        "{\"ssid2\":\"a\",\"ssid2\":\"b\"}",
        "{\"ssid2\":\"a\"} x",
        "{\"ssid2\":\"a\",\"pass2\":\"short\"}",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
        assert(!wifi_cfg_apply_json(bad[i], &c, why, sizeof(why)));
        assert(!memcmp(&c, &before, sizeof(c)));
    }
    assert(!wifi_cfg_apply_json("{\"tx\":1}", &c, why, sizeof(why)) && !strcmp(why, "Unknown or repeated setting: tx"));
    // GET /wificfg: names and priorities, never a password
    char out[WIFI_CFG_OUT_BYTES];
    c = base();
    strcpy(c.net[1].ssid, "q\"s");
    strcpy(c.ap_pass, "apsecret");
    assert(wifi_cfg_format(&c, out, sizeof(out)) > 0);
    assert(strstr(out, "{\"ssid\":\"home\",\"prio\":5,\"pass\":true}") && strstr(out, "{\"ssid\":\"q\\\"s\",\"prio\":5,\"pass\":false}"));
    assert(strstr(out, "\"ap_pass\":true,\"ota_user\":\"ota\",\"ota_pass\":true}"));
    assert(!strstr(out, "homepass1") && !strstr(out, "apsecret") && !strstr(out, "ota-secret"));
    // The longest answer fits; a short buffer fails
    wifi_cfg_t big = c;
    for (int n = 0; n < WIFI_NETS_MAX; n++) memset(big.net[n].ssid, '"', APP_CONFIG_SSID_MAX_LEN);
    memset(big.ota_user, '\\', APP_CONFIG_OTA_USER_MAX_LEN);
    assert(wifi_cfg_format(&big, out, sizeof(out)) > 0);
    assert(wifi_cfg_format(&c, out, 40) == -1);
    puts("host_wifi_cfg: all tests passed");
    return 0;
}
