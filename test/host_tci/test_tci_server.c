/* SPDX-License-Identifier: GPL-3.0-only */
// Host test of the TCI server's transmit logic (main/tci.c) against stubs of the HTTP server, the CAT client and
// tx.c (whose own state machine host_tx tests): who may key, with what, the TX_CHRONO requests, the TX audio to the
// voice path, the heartbeat, and every way a transmission ends. Nothing here keys a radio.
#include <assert.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#define portENTER_CRITICAL(m) do { (void)(m); } while (0)
#define portEXIT_CRITICAL(m) do { (void)(m); } while (0)

#include "../../main/tci.c"

int64_t g_now_us = 1000000;

// ---- The HTTP server -------------------------------------------------------------------------------------------

static httpd_open_func_t s_open;
static httpd_close_func_t s_close;
static esp_err_t (*s_handler)(httpd_req_t *);
static int s_fds[8], s_nfds;

typedef struct {
    char text[16384];
    unsigned chronos, chrono_frames, pings;
    uint32_t chrono_rate, chrono_type, chrono_count_next;
} out_t;
static out_t s_out[64];   // by fd

static httpd_ws_frame_t s_in;   // the frame a client "sends"

bool httpd_uri_match_wildcard(const char *t, const char *u, size_t n) { (void)t; (void)u; (void)n; return true; }
esp_err_t httpd_start(httpd_handle_t *h, const httpd_config_t *c)
{
    *h = (void *)1;
    s_open = c->open_fn;
    s_close = c->close_fn;
    return ESP_OK;
}
esp_err_t httpd_stop(httpd_handle_t h) { (void)h; return ESP_OK; }
esp_err_t httpd_register_uri_handler(httpd_handle_t h, const httpd_uri_t *u) { (void)h; s_handler = u->handler; return ESP_OK; }
esp_err_t httpd_queue_work(httpd_handle_t h, httpd_work_fn_t fn, void *arg) { (void)h; fn(arg); return ESP_OK; }
esp_err_t httpd_get_client_list(httpd_handle_t h, size_t *n, int *fds)
{
    (void)h;
    size_t k = 0;
    for (int i = 0; i < s_nfds && k < *n; ++i) fds[k++] = s_fds[i];
    *n = k;
    return ESP_OK;
}
httpd_ws_client_info_t httpd_ws_get_fd_info(httpd_handle_t h, int fd) { (void)h; (void)fd; return HTTPD_WS_CLIENT_WEBSOCKET; }
static bool s_send_fail[32];
static bool s_limited[32];       // this client's socket takes only s_room bytes more
static size_t s_room[32];
static unsigned s_send_calls, s_close_triggers;
static uint8_t s_wire[32][65536];   // the bytes of a frame not complete yet
static size_t s_wire_n[32];
static unsigned s_audio[32], s_pongs[32], s_closes[32];
static bool s_nodelay[32];

/** A whole frame arrived at the client */
static void got_frame(int fd, unsigned type, const uint8_t *p, size_t len)
{
    out_t *o = &s_out[fd];
    if (type == HTTPD_WS_TYPE_TEXT) {
        strncat(o->text, (const char *)p, len);
    } else if (type == HTTPD_WS_TYPE_PING) {
        o->pings++;
    } else if (type == HTTPD_WS_TYPE_PONG) {
        s_pongs[fd]++;
    } else if (type == HTTPD_WS_TYPE_CLOSE) {
        s_closes[fd]++;
    } else if (type == HTTPD_WS_TYPE_BINARY && len == TCI_HEADER_BYTES) {
        uint32_t v[16];
        for (int i = 0; i < 16; ++i) v[i] = get_le32(p + 4 * i);
        if (v[8] == 0) o->chrono_count_next = 0;   // each transmission counts from 0 (the spec)
        assert(v[6] == TCI_STREAM_TX_CHRONO && v[8] == o->chrono_count_next);
        o->chrono_count_next++;
        o->chronos++;
        o->chrono_frames += v[5] / v[7];
        o->chrono_rate = v[1];
        o->chrono_type = v[2];
    } else {
        assert(type == HTTPD_WS_TYPE_BINARY && get_le32(p + 24) == TCI_STREAM_RX_AUDIO);
        assert(len == TCI_HEADER_BYTES + get_le32(p + 20) * tci_sample_bytes(get_le32(p + 8)));
        assert(get_le32(p + 32) == s_audio[fd]);   // Stream.count: no block missing or cut
        s_audio[fd]++;
    }
}
ssize_t test_send(int fd, const void *data, size_t len, int flags)
{
    assert(flags == MSG_DONTWAIT && len > 0);
    s_send_calls++;
    if (s_send_fail[fd]) {
        errno = ECONNRESET;
        return -1;
    }
    if (s_limited[fd]) {
        if (s_room[fd] == 0) {
            errno = EAGAIN;
            return -1;
        }
        if (len > s_room[fd]) len = s_room[fd];
        s_room[fd] -= len;
    }
    uint8_t *w = s_wire[fd];
    assert(s_wire_n[fd] + len <= sizeof(s_wire[fd]));
    memcpy(w + s_wire_n[fd], data, len);
    s_wire_n[fd] += len;
    for (;;) {
        const size_t n = s_wire_n[fd];
        if (n < 2) break;
        assert((w[0] & 0xF0) == 0x80 && w[1] <= 126);   // FIN, no mask: the stream is still in step
        const size_t head = w[1] == 126 ? 4 : 2;
        if (n < head) break;
        const size_t body = head == 4 ? (size_t)w[2] << 8 | w[3] : w[1];
        if (n < head + body) break;
        got_frame(fd, w[0] & 15, w + head, body);
        s_wire_n[fd] = n - head - body;
        memmove(w, w + head + body, s_wire_n[fd]);
    }
    return (ssize_t)len;
}
int test_setsockopt(int fd, int level, int name, const void *value, socklen_t len)
{
    if (level == IPPROTO_TCP && name == TCP_NODELAY && len == sizeof(int)) s_nodelay[fd] = *(const int *)value != 0;
    return 0;
}
esp_err_t httpd_ws_recv_frame(httpd_req_t *r, httpd_ws_frame_t *f, size_t max)
{
    (void)r;
    if (max == 0) {
        f->type = s_in.type;
        f->len = s_in.len;
        return ESP_OK;
    }
    assert(s_in.len <= max);
    memcpy(f->payload, s_in.payload, s_in.len);
    f->len = s_in.len;
    return ESP_OK;
}
int httpd_req_to_sockfd(httpd_req_t *r) { return r->fd; }
esp_err_t httpd_sess_trigger_close(httpd_handle_t h, int fd) { (void)h; (void)fd; s_close_triggers++; return ESP_OK; }

int test_getpeername(int fd, struct sockaddr *addr, socklen_t *len)
{
    (void)fd;
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(0xC0A80105)};   // 192.168.1.5
    memcpy(addr, &a, sizeof(a));
    *len = sizeof(a);
    return 0;
}
int test_close(int fd) { (void)fd; return 0; }
size_t heap_caps_get_free_size(unsigned caps) { (void)caps; return 64 * 1024; }

// ---- The board -------------------------------------------------------------------------------------------------

static bool s_remote_tx = true, s_tci_tx = true, s_ro;
static unsigned s_power_w;
static int s_power_calls;

void app_config_get(app_config_t *cfg) { memset(cfg, 0, sizeof(*cfg)); }
bool app_config_service(const app_config_t *cfg, app_service_id_t id, net_service_t *out)
{
    (void)cfg;
    assert(id == APP_SERVICE_TCI);
    memset(out, 0, sizeof(*out));
    out->enabled = true;
    out->read_only = s_ro;
    out->port = TCI_DEFAULT_PORT;
    return true;
}
bool app_config_tci_tx(void) { return s_tci_tx && !s_ro; }
bool app_config_tx_enabled(void) { return s_remote_tx; }

void cat_get_state(cat_state_t *s)
{
    memset(s, 0, sizeof(*s));
    s->connected = s->can_control = true;
    s->freq_main = 14074000;
    s->freq_sub = 14080000;
    s->freq_min = 30000;
    s->freq_max = 470000000;
    s->mode_main_raw = 'C';
    s->mode_sub_raw = '2';
    s->tx_power_w = 10;
    s->tx_power_head = 1;
    snprintf(s->rig_name, sizeof(s->rig_name), "FTX-1");
}
esp_err_t cat_set_freq(bool sub, uint32_t hz) { (void)sub; (void)hz; return ESP_OK; }
esp_err_t cat_set_vfo_mode(bool b, const char *m) { (void)b; (void)m; return ESP_OK; }
esp_err_t cat_set_split(bool on) { (void)on; return ESP_OK; }
esp_err_t cat_set_volume(bool sub, uint8_t v) { (void)sub; (void)v; return ESP_OK; }
esp_err_t cat_set_tx_power(unsigned w)
{
    s_power_calls++;
    s_power_w = w;
    return s_remote_tx ? ESP_OK : ESP_ERR_INVALID_STATE;
}
static rx_ring_t s_ring;
static uint8_t s_ring_mem[1500 * 192];   // 1.5 s of 48 kHz stereo, as the board's
static bool s_have_audio;
const char *web_rx_tap_join(usb_audio_format_t *f)
{
    if (!s_have_audio) return "No audio in this test";
    *f = (usb_audio_format_t){.sample_rate = 48000, .channels = 2, .subframe_size = 2, .bit_resolution = 16};
    return NULL;
}
const rx_ring_t *web_rx_tap_ring(void) { return &s_ring; }
bool web_rx_tap_gone(void) { return false; }
void web_rx_tap_leave(void) {}

// ---- tx.c: one owner, keyed or not, and what the TCI server asked of it ------------------------------------------

static tx_state_t s_tx = {.reason = ""};
static const char *s_key_refusal;   // the next key fails with this
static unsigned s_acquires, s_keys_audio, s_keys_ptt, s_keys_tune, s_releases, s_heartbeats, s_voice_frames;
static const char *s_release_reason;
static int16_t s_voice_last[TX_VOICE_SAMPLES];

bool tx_acquire(uint32_t owner)
{
    s_acquires++;
    if (!s_remote_tx || s_tx.phase != TX_IDLE) return false;
    s_tx = (tx_state_t){.phase = TX_ARMED, .owner = owner, .reason = ""};
    return true;
}
static bool key(uint32_t owner, unsigned *count)
{
    ++*count;
    assert(s_tx.phase == TX_ARMED && s_tx.owner == owner);
    if (s_key_refusal) {
        s_tx = (tx_state_t){.phase = TX_IDLE, .reason = s_key_refusal};
        return false;
    }
    s_tx.phase = TX_KEYED;
    return true;
}
bool tx_key(uint32_t owner) { return key(owner, &s_keys_ptt); }
bool tx_key_tci_audio(uint32_t owner) { return key(owner, &s_keys_audio); }
bool tx_key_tone(uint32_t owner, tx_tone_t tone, int dbfs)
{
    assert(tone == TX_TONE_SINGLE && dbfs == TX_TONE_DEFAULT_DBFS);
    return key(owner, &s_keys_tune);
}
bool tx_submit_voice(uint32_t owner, const uint8_t *frame, size_t length)
{
    assert(owner == s_tx.owner && s_tx.phase == TX_KEYED && length == TX_VOICE_FRAME_BYTES && frame[0] == 3 &&
           frame[1] == TX_VOICE_RATE / 8000);
    for (int i = 0; i < TX_VOICE_SAMPLES; ++i) s_voice_last[i] = (int16_t)(frame[2 + 2 * i] | frame[3 + 2 * i] << 8);
    s_voice_frames++;
    return true;
}
void tx_heartbeat(uint32_t owner)
{
    if (owner == s_tx.owner) s_heartbeats++;
}
void tx_release(uint32_t owner, const char *reason)
{
    if (owner != s_tx.owner || s_tx.phase == TX_IDLE) return;
    s_releases++;
    s_release_reason = reason;
    s_tx = (tx_state_t){.phase = TX_IDLE, .reason = reason};   // TX0 and RX at once, here
}
tx_state_t tx_get_state(void) { return s_tx; }
tx_voice_stats_t tx_voice_stats(void) { return (tx_voice_stats_t){.target_ms = 200}; }

// ---- Helpers ---------------------------------------------------------------------------------------------------

static void client_open(int fd)
{
    assert(s_open((void *)1, fd) == ESP_OK);
    s_fds[s_nfds++] = fd;
    memset(&s_out[fd], 0, sizeof(s_out[fd]));
    s_wire_n[fd] = 0;
    s_audio[fd] = 0;
    assert(s_nodelay[fd]);
}
static void client_close(int fd)
{
    for (int i = 0; i < s_nfds; ++i) {
        if (s_fds[i] == fd) s_fds[i] = s_fds[--s_nfds];
    }
    s_close((void *)1, fd);
}
static void tick(int64_t us)
{
    g_now_us += us;
    tick_timer(NULL);
}
static void send_text(int fd, const char *text)
{
    s_out[fd].text[0] = 0;
    s_in = (httpd_ws_frame_t){.type = HTTPD_WS_TYPE_TEXT, .payload = (uint8_t *)text, .len = strlen(text)};
    httpd_req_t r = {.method = 0, .fd = fd};
    assert(s_handler(&r) == ESP_OK);
}
static void send_bin(int fd, httpd_ws_type_t type, uint8_t *data, size_t len)
{
    s_in = (httpd_ws_frame_t){.type = type, .payload = data, .len = len};
    httpd_req_t r = {.method = 0, .fd = fd};
    assert(s_handler(&r) == ESP_OK);
}
/** A TX audio block: frames of a 1 kHz tone, 48 kHz float32 stereo (the clients' default) */
static size_t tx_block(uint8_t *b, unsigned frames, unsigned *phase)
{
    static int16_t v[2 * 4096];
    for (unsigned i = 0; i < frames; ++i, ++*phase) {
        v[2 * i] = (int16_t)lrint(12000 * sin(2 * M_PI * 1000.0 * *phase / 48000));
        v[2 * i + 1] = 0;
    }
    tci_audio_header(b, 0, 48000, TCI_FLOAT32, 2 * frames, TCI_STREAM_TX_AUDIO, 2, 0);
    return TCI_HEADER_BYTES + tci_put_samples(b + TCI_HEADER_BYTES, v, 2 * frames, TCI_FLOAT32);
}
static void reset_counts(void)
{
    s_acquires = s_keys_audio = s_keys_ptt = s_keys_tune = s_releases = s_heartbeats = s_voice_frames = 0;
    s_release_reason = NULL;
}

// ---- Tests -----------------------------------------------------------------------------------------------------

static void test_audio_tx(void)
{
    static uint8_t b[TCI_HEADER_BYTES + 2 * 4096 * 4];
    client_open(10);
    tick(30000);
    assert(strstr(s_out[10].text, "tx_enable:0,true;") && strstr(s_out[10].text, "ready;"));

    // TRX with TCI audio: keyed through tx.c for audio, answered true, its buffer (50 ms) asked for at once
    reset_counts();
    send_text(10, "trx:0,true,tci;");
    assert(s_acquires == 1 && s_keys_audio == 1 && s_tx.phase == TX_KEYED && s_tx.owner == TCI_TX_OWNER + 0);
    assert(!strcmp(s_out[10].text, "trx:0,true;"));
    assert(s_out[10].chrono_frames == 9600 && s_out[10].chronos == 10);   // 200 ms ahead: 9 x 1024 + 384 frames
    assert(s_out[10].chrono_rate == 48000 && s_out[10].chrono_type == TCI_FLOAT32);
    assert(tci_stats().tx_keyed && tci_stats().tx_starts == 1);
    // The same TRX again: still keyed, nothing new
    send_text(10, "trx:0,true,tci;");
    assert(s_acquires == 1 && !strcmp(s_out[10].text, "trx:0,true;"));

    // Its audio: 20 ms blocks to the voice path in 20 ms frames, each block a heartbeat
    unsigned phase = 0;
    for (int k = 0; k < 10; ++k) {
        const size_t len = tx_block(b, 960, &phase);
        send_bin(10, HTTPD_WS_TYPE_BINARY, b, len);
    }
    assert(s_heartbeats == 10 && s_voice_frames >= 9 && s_voice_frames <= 10);
    int peak = 0;
    for (int i = 0; i < TX_VOICE_SAMPLES; ++i) peak = abs(s_voice_last[i]) > peak ? abs(s_voice_last[i]) : peak;
    assert(peak > 11000 && peak < 12600);
    assert(tci_stats().tx_blocks == 10);
    // An RX audio block or a bad one is no heartbeat and no audio
    const size_t len = tx_block(b, 960, &phase);
    b[24] = TCI_STREAM_RX_AUDIO;
    send_bin(10, HTTPD_WS_TYPE_BINARY, b, len);
    b[24] = TCI_STREAM_TX_AUDIO;
    b[4] = 0x44; b[5] = 0xAC; b[6] = 0; b[7] = 0;   // 44100 Hz
    send_bin(10, HTTPD_WS_TYPE_BINARY, b, len);
    assert(s_heartbeats == 10);
    // Pongs and text do not keep TCI audio alive: only its audio does
    send_bin(10, HTTPD_WS_TYPE_PONG, (uint8_t *)"t", 1);
    send_text(10, "vfo:0,0;");
    assert(s_heartbeats == 10);

    // The time goes by: TX_CHRONO asks for it in real time (48000 frames a second), with pings every 500 ms
    const unsigned asked = s_out[10].chrono_frames;
    for (int k = 0; k < 34; ++k) tick(30000);   // 1.02 s
    const unsigned more = s_out[10].chrono_frames - asked;
    assert(more >= 48000 * 1.02 - 960 && more <= 48000 * 1.02 + 1);
    assert(s_out[10].pings == 2);

    // A second client may not key while the first does; nor in PTT or TUNE
    client_open(11);
    tick(30000);
    reset_counts();
    send_text(11, "trx:0,true,tci;");
    assert(s_acquires == 0 && !strcmp(s_out[11].text, "trx:0,false;"));
    send_text(11, "tune:0,true;");
    assert(s_acquires == 0 && !strcmp(s_out[11].text, "tune:0,false;"));
    assert(!strcmp(tci_stats().tx_last, "another TCI client transmits"));
    // ... nor end it
    send_text(11, "trx:0,false;");
    assert(s_releases == 0 && s_tx.phase == TX_KEYED && !strcmp(s_out[11].text, "trx:0,false;"));

    // TRX false from the keying client: released, answered false, no more chronos
    send_text(10, "trx:0,false;");
    assert(s_releases == 1 && !strcmp(s_release_reason, "TCI TRX off") && s_tx.phase == TX_IDLE);
    assert(!strcmp(s_out[10].text, "trx:0,false;") && !tci_stats().tx_keyed);
    const unsigned chronos = s_out[10].chronos;
    tick(30000);
    tick(30000);
    assert(s_out[10].chronos == chronos);
    client_close(11);
}

static void test_ends(void)
{
    static uint8_t b[TCI_HEADER_BYTES + 2 * 4096 * 4];
    unsigned phase = 0;
    // The keying client disconnects: TX off at once
    reset_counts();
    send_text(10, "trx:0,true,tci;");
    assert(s_tx.phase == TX_KEYED);
    client_close(10);
    assert(s_releases == 1 && !strcmp(s_release_reason, "TCI client disconnected") && s_tx.phase == TX_IDLE);
    assert(!tci_stats().tx_keyed && !strcmp(tci_stats().tx_last, "TCI client disconnected"));

    // tx.c stops it (time limit, SWR, heartbeat lost ...): the client is told on the next tick
    client_open(12);
    tick(30000);
    send_text(12, "trx:0,true,tci;");
    const size_t len = tx_block(b, 960, &phase);
    send_bin(12, HTTPD_WS_TYPE_BINARY, b, len);
    s_tx = (tx_state_t){.phase = TX_KEYED, .owner = s_tx.owner, .stopping = true, .reason = "TX time limit"};
    s_out[12].text[0] = 0;
    tick(30000);
    assert(s_out[12].text[0] == 0);   // still stopping (TX0 sent, waiting for RX): nothing yet
    s_tx = (tx_state_t){.phase = TX_IDLE, .reason = "TX time limit"};
    tick(30000);
    assert(!strcmp(s_out[12].text, "trx:0,false;") && !strcmp(tci_stats().tx_last, "TX time limit"));
    // Audio after the end goes nowhere
    reset_counts();
    send_bin(12, HTTPD_WS_TYPE_BINARY, b, len);
    assert(s_voice_frames == 0 && s_heartbeats == 0);

    // A refusal from tx.c (mode, SWR state, USB audio ...): answered false, the reason kept
    s_key_refusal = "Select USB or LSB for microphone TX";
    send_text(12, "trx:0,true,tci;");
    assert(!strcmp(s_out[12].text, "trx:0,false;") && s_tx.phase == TX_IDLE);
    assert(!strcmp(tci_stats().tx_last, "Select USB or LSB for microphone TX"));
    s_key_refusal = NULL;

    // PTT (the radio's own audio): pongs and messages are its heartbeat; TUNE during it unkeys and is refused
    reset_counts();
    send_text(12, "trx:0,true;");
    assert(s_keys_ptt == 1 && !strcmp(s_out[12].text, "trx:0,true;"));
    send_bin(12, HTTPD_WS_TYPE_PONG, (uint8_t *)"t", 1);
    send_text(12, "vfo:0,0;");
    assert(s_heartbeats == 2);
    send_text(12, "tune:0,true;");
    assert(s_releases == 1 && s_tx.phase == TX_IDLE && strstr(s_out[12].text, "trx:0,false;") &&
           strstr(s_out[12].text, "tune:0,false;"));

    // TUNE: a tone through tx.c, tune:0,true pushed while it runs
    reset_counts();
    send_text(12, "tune:0,true;");
    assert(s_keys_tune == 1 && !strcmp(s_out[12].text, "tune:0,true;"));
    send_text(12, "tune:0,false;");
    assert(s_releases == 1 && !strcmp(s_release_reason, "TCI TUNE off") && !strcmp(s_out[12].text, "tune:0,false;"));

    // DRIVE: percent of the field head's 10 W, at least the radio's 5 W
    send_text(12, "drive:0,30;");
    assert(s_power_calls == 1 && s_power_w == 5 && !strcmp(s_out[12].text, "drive:0,30;"));
    send_text(12, "drive:0,80;");
    assert(s_power_calls == 2 && s_power_w == 8);

    // Remote TX off (serial menu): TX_ENABLE false is pushed, TRX answered with the state, tx.c not asked
    s_remote_tx = false;
    s_out[12].text[0] = 0;
    tick(30000);
    assert(strstr(s_out[12].text, "tx_enable:0,false;"));
    reset_counts();
    send_text(12, "trx:0,true,tci;");
    assert(s_acquires == 0 && !strcmp(s_out[12].text, "trx:0,false;"));
    send_text(12, "drive:0,50;");
    assert(s_power_calls == 2 && !strcmp(s_out[12].text, "drive:0,100;"));   // the radio's 10 W of 10
    s_remote_tx = true;
    client_close(12);

    // A program slower than real time: at most twice the lead (400 ms) asked for and not answered, so its
    // TRX:0,false; does not queue behind seconds of audio; what it sends back opens the way again
    client_open(14);
    tick(30000);
    send_text(14, "trx:0,true,tci;");
    assert(s_tx.phase == TX_KEYED);
    const unsigned asked0 = s_out[14].chrono_frames;
    for (int k = 0; k < 10; ++k) tick(30000);   // 300 ms, nothing back
    assert(s_out[14].chrono_frames - asked0 == 19200 - 9600 && s_out[14].chrono_frames == 19200);
    unsigned ph = 0;
    const size_t blen = tx_block(b, 960, &ph);
    for (int k = 0; k < 4; ++k) send_bin(14, HTTPD_WS_TYPE_BINARY, b, blen);
    tick(30000);
    assert(s_out[14].chrono_frames == 19200 + 4 * 960);
    send_text(14, "trx:0,false;");
    client_close(14);

    // The program resets the connection while keyed: the first failed send releases TX at once and closes the
    // client once; nothing more is sent to it on the next ticks
    client_open(13);
    tick(30000);
    reset_counts();
    send_text(13, "trx:0,true,tci;");
    assert(s_tx.phase == TX_KEYED);
    s_send_fail[13] = true;
    s_close_triggers = 0;
    tick(30000);
    tick(30000);
    assert(s_releases == 1 && !strcmp(s_release_reason, "TCI client connection lost") && s_tx.phase == TX_IDLE);
    assert(s_close_triggers == 1 && !tci_stats().tx_keyed);
    const unsigned calls = s_send_calls;
    for (int k = 0; k < 10; ++k) tick(30000);
    assert(s_send_calls == calls);
    s_send_fail[13] = false;
    client_close(13);
    assert(s_releases == 1);
}

/** WSJT-X restarting its TCI link may leave the old connection open: with all places taken, a new connection from
 *  the same address replaces the oldest one of that address instead of being refused ("TCI SDR is not switched on") */
static void test_replace(void)
{
    for (int fd = 20; fd < 24; ++fd) client_open(fd);
    tick(30000);
    assert(strstr(s_out[20].text, "start;") && strstr(s_out[23].text, "ready;"));
    s_close_triggers = 0;
    s_fds[s_nfds++] = 24;   // the server counts the new socket among its open ones
    memset(&s_out[24], 0, sizeof(s_out[24]));
    assert(s_open((void *)1, 24) == ESP_OK);
    assert(s_close_triggers == 1);
    client_close(20);       // httpd closes the replaced one
    tick(30000);
    assert(strstr(s_out[24].text, "start;") && strstr(s_out[24].text, "ready;"));
    for (int fd = 21; fd < 25; ++fd) client_close(fd);
}

/** 30 ms of the radio's audio, then the tick */
static void audio_ticks(int n)
{
    static uint8_t pcm[30 * 192];
    while (n-- > 0) {
        rx_ring_write(&s_ring, pcm, sizeof(pcm));
        tick(30000);
    }
}

/** A client whose socket is full loses only its own audio: no wait, no cut frame, and /status counts it */
static void test_slow_client(void)
{
    static uint8_t b[TCI_HEADER_BYTES + 2 * 4096 * 4];
    rx_ring_init(&s_ring, s_ring_mem, sizeof(s_ring_mem), 4);
    s_have_audio = true;
    g_now_us += TCI_JOIN_RETRY_US;
    client_open(25);
    client_open(26);
    tick(30000);
    send_text(25, "audio_start:0;");
    send_text(26, "audio_start:0;");
    audio_ticks(1);
    const unsigned a25 = s_audio[25], a26 = s_audio[26];
    audio_ticks(100);   // 3 s: 144000 frames in blocks of 1024
    assert(s_audio[25] - a25 >= 140 && s_audio[25] - a25 <= 141 && s_audio[26] - a26 >= 140);
    assert(tci_stats().skips == 0 && tci_stats().stalls == 0);

    // 25's socket takes 5000 bytes more (a cut block), then nothing for 300 ms; 26 and its TX go on
    const unsigned b25 = s_audio[25], b26 = s_audio[26];
    s_limited[25] = true;
    s_room[25] = 5000;
    send_text(26, "trx:0,true,tci;");
    unsigned phase = 0;
    for (int i = 0; i < 10; ++i) {
        audio_ticks(1);
        const size_t len = tx_block(b, 1440, &phase);
        send_bin(26, HTTPD_WS_TYPE_BINARY, b, len);
    }
    assert(s_audio[25] == b25 && s_wire_n[25] == 5000 && s_audio[26] - b26 >= 14);
    assert(s_tx.phase == TX_KEYED && tci_stats().stalls == 1);
    // Its ping during that: the pong waits behind the cut block
    send_bin(25, HTTPD_WS_TYPE_PING, (uint8_t *)"x", 1);
    assert(s_pongs[25] == 0);
    s_limited[25] = false;
    audio_ticks(1);
    // Under 0.5 s: everything arrives late, nothing is lost
    assert(s_pongs[25] == 1 && s_audio[25] - b25 >= s_audio[26] - b26 - 1 && tci_stats().skips == 0);
    assert(tci_stats().stall_max_ms >= 270 && tci_stats().stall_max_ms <= 330);
    send_text(26, "trx:0,false;");

    // 900 ms: skipped to the newest 100 ms and counted, once the lag passes 500 ms; 26 loses nothing
    const unsigned c25 = s_audio[25], c26 = s_audio[26];
    s_limited[25] = true;
    s_room[25] = 100;
    audio_ticks(30);
    s_limited[25] = false;
    audio_ticks(2);
    assert(s_audio[26] - c26 >= 44 && s_audio[25] > c25 && s_audio[25] - c25 < 30);
    assert(tci_stats().skips >= 1 && tci_stats().skipped_ms >= 400 && tci_stats().skipped_ms <= 900);

    // Nothing at all for 5 s: closed, once
    s_limited[25] = true;
    s_room[25] = 0;
    s_close_triggers = 0;
    audio_ticks(200);
    assert(s_close_triggers == 1 && s_audio[26] - c26 >= 320);
    client_close(25);
    s_limited[25] = false;

    // A close frame is answered and ends the session
    s_in = (httpd_ws_frame_t){.type = HTTPD_WS_TYPE_CLOSE, .payload = (uint8_t *)"\x03\xe8", .len = 2};
    httpd_req_t r = {.fd = 26};
    assert(s_handler(&r) == ESP_FAIL && s_closes[26] == 1);
    client_close(26);
    tick(30000);
    s_have_audio = false;
}

int main(void)
{
    assert(tci_start() == ESP_OK && s_tci && s_tci->tx_cfg);
    test_audio_tx();
    test_ends();
    test_replace();
    test_slow_client();
    printf("host_tci server: OK\n");
    return 0;
}
