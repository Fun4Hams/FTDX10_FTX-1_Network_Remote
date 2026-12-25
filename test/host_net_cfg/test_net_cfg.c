/* SPDX-License-Identifier: GPL-3.0-only */
// Host test: the page's Network settings (main/net_cfg.c): parsing, ranges, ports that must differ, the old TX
// password key refused (gone since 2026-12-10), nothing changed on an error, and the JSON for GET /netcfg.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "net_cfg.h"

static app_config_t base(void)
{
    app_config_t c = {0};
    c.rigctl_port = 4532; c.yaesu_port = 4533; c.acc_web_port = 8081; c.log_udp_port = 2241; c.tci_port = 40001;
    strcpy(c.hostname, "ftdx10-remote"); c.tx_enabled = true; c.tx_max_seconds = 120;
    c.swr_max = 30;
    return c;
}

int main(void)
{
    char why[96];
    app_config_t c = base();
    assert(net_cfg_apply_json("{\"rigctl_on\":true,\"rigctl_port\":4600,\"rigctl_allow\":\" 192.168.1.5, 10.8.0.0/16\","
                              "\"rigctl_ro\":true,\"yaesu_allow\":\"192.168.1.0/24\","
                              "\"yaesu_on\":true,\"yaesu_trace\":true,\"cat_console\":true,\"log_udp_ip\":\"192.168.1.10\","
                              "\"log_udp_port\":2242,\"acc_web_on\":true,\"acc_web_port\":8082}", &c,
                              why, sizeof(why)));
    assert(c.rigctl_enabled && c.rigctl_port == 4600 && !strcmp(c.rigctl_allow, "192.168.1.5,10.8.0.0/16"));
    assert(c.rigctl_ro && !c.yaesu_ro && !strcmp(c.yaesu_allow, "192.168.1.0/24"));
    assert(c.yaesu_enabled && c.yaesu_debug && c.yaesu_port == 4533 && c.cat_console);
    assert(!strcmp(c.log_udp_ip, "192.168.1.10") && c.log_udp_port == 2242 && c.acc_web_enabled && c.acc_web_port == 8082);
    assert(c.tx_enabled && c.tx_max_seconds == 120);   // untouched
    // TCI: on, port, read-only, allowed clients
    assert(net_cfg_apply_json("{\"tci_on\":true,\"tci_port\":50001,\"tci_ro\":true,\"tci_allow\":\"10.8.0.0/16\"}",
                              &c, why, sizeof(why)));
    assert(c.tci_enabled && c.tci_port == 50001 && c.tci_ro && !strcmp(c.tci_allow, "10.8.0.0/16"));
    // Clearing: "" = any client / Log4OM off
    assert(net_cfg_apply_json("{\"rigctl_allow\":\"\",\"yaesu_allow\":\"\",\"log_udp_ip\":\"\"}", &c, why, sizeof(why)));
    assert(!c.rigctl_allow[0] && !c.yaesu_allow[0] && !c.log_udp_ip[0]);
    // Errors leave the settings as they were
    const app_config_t before = c;
    const char *bad[] = {
        "{\"pass\":\"secret1\",\"rigctl_port\":4600}",              // the old TX password key
        "{\"rigctl_port\":80}",                      // 80 / 443 are the web server's
        "{\"rigctl_port\":0}",
        "{\"rigctl_port\":70000}",
        "{\"yaesu_port\":4600}",                     // the same as NET rigctl
        "{\"acc_web_port\":4533}",
        "{\"tci_port\":4533}",                       // the same as Yaesu CAT
        "{\"tci_port\":443}",
        "{\"tci_allow\":\"10.8.0.1/16\"}",
        "{\"rigctl_allow\":\"192.168.1.256\"}",
        "{\"rigctl_allow\":\"192.168.1\"}",
        "{\"yaesu_allow\":\"192.168.1.5/24\"}",   // host bits under the prefix
        "{\"allowed_ip\":\"192.168.1.5\"}",       // the old key
        "{\"yaesu_ro\":1}",
        "{\"log_udp_ip\":\"pc.local\"}",
        "{\"rigctl_on\":1}",
        "{\"tx_enabled\":1}",
        "{\"tx_max_seconds\":9}",                    // the serial menu's ranges: 10..600 s
        "{\"tx_max_seconds\":601}",
        "{\"swr_max_x10\":14}",                      // 1.5..3.0
        "{\"swr_max_x10\":31}",
        "{\"com_cat_baud\":14400}",                  // 4800, 9600, 19200, 38400, 57600, 115200
        "{\"hostname\":\"Other\"}",                  // lowercase a-z, 0-9, '-'
        "{\"hostname\":\"-x\"}",
        "{\"hostname\":\"a.local\"}",
        "{\"rigctl_on\":true,\"rigctl_on\":false}",
        "{\"rigctl_on\":true} trailing",
        "{\"log_udp_ip\":\"a\\\"b\"}",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
        assert(!net_cfg_apply_json(bad[i], &c, why, sizeof(why)));
        assert(!memcmp(&c, &before, sizeof(c)));
    }
    assert(!net_cfg_apply_json("{\"pass\":\"x\"}", &c, why, sizeof(why)) &&
           !strcmp(why, "Unknown or repeated setting: pass"));
    assert(net_cfg_apply_json("{}", &c, why, sizeof(why)) && !memcmp(&c, &before, sizeof(c)));
    // The other serial-menu switches (the fork owner's request, 2026-12-15)
    assert(net_cfg_apply_json("{\"tx_enabled\":false,\"tx_max_seconds\":600,\"swr_max_x10\":15,\"yaesu_full\":true,"
                              "\"tci_tx\":true,\"board_log\":true,\"com_cat\":true,\"com_cat_baud\":115200,"
                              "\"hostname\":\"shack-2\"}", &c, why, sizeof(why)));
    assert(!c.tx_enabled && c.tx_max_seconds == 600 && c.swr_max == 15 && c.yaesu_full && c.tci_tx && c.board_log);
    assert(c.com_cat && c.com_cat_baud == 115200 && !strcmp(c.hostname, "shack-2"));
    assert(net_cfg_apply_json("{\"hostname\":\"\",\"tx_max_seconds\":10,\"swr_max_x10\":30}", &c, why, sizeof(why)));
    assert(!strcmp(c.hostname, APP_CONFIG_DEFAULT_HOSTNAME) && c.tx_max_seconds == 10 && c.swr_max == 30);
    // GET /netcfg: the settings; never a password
    char out[NET_CFG_OUT_BYTES];
    c = base();
    c.yaesu_full = true;
    c.tci_tx = true;
    c.tx_heartbeat_ds = 30;
    assert(net_cfg_format(&c, out, sizeof(out)) > 0);
    assert(strstr(out, "\"rigctl_port\":4532") && strstr(out, "\"acc_web_port\":8081") && strstr(out, "\"tx_heartbeat_x10\":30,\"yaesu_full\":true") &&
           strstr(out, "\"tci_tx\":true,\"board_log\":false,\"com_cat\":false,\"com_cat_baud\":0}"));
    assert(strstr(out, "\"rigctl_ro\":false") && strstr(out, "\"yaesu_allow\":\"\""));
    assert(strstr(out, "\"tci_on\":false,\"tci_port\":40001,\"tci_ro\":false,\"tci_allow\":\"\""));
    assert(strstr(out, "\"hostname\":\"ftdx10-remote\"") && !strstr(out, "pass"));
    // The longest answer (three full client lists) fits
    app_config_t big = c;
    for (int i = 0; i < 3; ++i) {
        char *l = i == 0 ? big.rigctl_allow : i == 1 ? big.yaesu_allow : big.tci_allow;
        memset(l, '1', NET_ACL_TEXT_MAX);
        l[NET_ACL_TEXT_MAX] = '\0';
    }
    strcpy(big.log_udp_ip, "255.255.255.255");
    big.com_cat_baud = 115200;
    big.tx_max_seconds = 600;
    memset(big.hostname, 'h', sizeof(big.hostname) - 1);
    assert(net_cfg_format(&big, out, sizeof(out)) > 0);
    assert(net_cfg_format(&c, out, 40) == -1);
    puts("host_net_cfg: all tests passed");
    return 0;
}
