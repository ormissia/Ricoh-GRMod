// SPDX-License-Identifier: GPL-2.0-only
// Ricoh GR IV HDF 1.21. Only the UI task may touch the native widgets.
#include <stdint.h>
#include <stddef.h>

#define ROM(addr, ret, ...) ((ret (*)(__VA_ARGS__))(uintptr_t)(addr))
#define APP ROM(0x53240cac, void *, void)
#define QUEUE ROM(0x53240e20, volatile uint32_t *, void *)
#define DELAY ROM(0x5390a920, void, unsigned)
#define GET(x) __atomic_load_n(&(x), __ATOMIC_ACQUIRE)
#define PUT(x,v) __atomic_store_n(&(x), (v), __ATOMIC_RELEASE)
#define CARD "/media/storage1/GRLIFE/AIRDROP/"
#define AIR "sh /tmp/grl_a/air.sh "
#define CHECK "cd " CARD " && /bin/busybox.nosuid sha256sum "

enum { CLOSED, SETUP, SETTINGS, SAVING, SEARCH, RESTORING, RESTORED, ERROR };
enum { IDLE, SEND, CANCEL, WRITING, POSTED, TUNE, RESCAN };
enum { DISP = 4, KEY_MENU, OK = 8, UP, DOWN, LEFT, RIGHT, FN = 27 };
enum { SINGLE = 0x04000001, MS = 27000, CLEANUP = 200 };
enum { READY, CONNECTING, PACKING, WAITING, UPLOADING };
enum { DELIVERED = 1, DECLINED, FAILED, TIMEOUT, CANCELLED, NO_FILE, OFFLINE, BAD_FORMAT, UNREACHABLE, INTERRUPTED, PACK_FAILED };
typedef struct { char id[64], name[80]; } Peer;
typedef struct {
    unsigned count, busy, sent, total, result, channel;
    Peer peers[8];
} View;
// Native text catalog descriptors, read synchronously by the Fn list.
typedef struct { uint8_t units, lines; uint16_t pad; uint16_t *data, text[44]; } Label;
typedef struct { uint8_t unused, count, pad, visible; uint16_t selected, ids[5]; } Rows;
typedef struct {
    uint8_t unused[0x1e8];
    void *list, *gap[5];
    uint8_t kind, mode, pad, preserve;
} Popup;
typedef void (*Layout)(Popup *, Rows *);
typedef struct {
    unsigned mode, since, running, action;
    Label labels[5];
    Layout layout;
    void *views[2];
    unsigned dirty;
    uint8_t *page;
    unsigned (*pending)(unsigned, unsigned);
    unsigned photo, medium, selected, format, consume_release, chinese;
    Peer target;
    View display, update;
    unsigned radio, search_seconds, empty_seconds;
    unsigned row, manual, draft_format, draft_manual, requested;
    unsigned progress, shown, flash_at, flash_ms, retry, lost, browsing, cancel;
    const char *notice, *failure;
} State;
_Static_assert(offsetof(State, labels) == 16 && sizeof(Label) == 96, "AirDrop text catalog");
_Static_assert(offsetof(Popup, list) == 0x1e8 && offsetof(Popup, mode) == 0x201, "Fn widgets");
_Static_assert(sizeof(State) <= 4096, "AirDrop state");

#define TR(en,cn) (s->chinese ? (cn) : (en))
static char *append(char *out, const char *src, unsigned room) {
    while (room > 1 && *src) { *out++ = *src++; --room; }
    *out = 0;
    return out;
}
#define COPY(dst,src) append((dst), (src), sizeof(dst))

static char *decimal(char *out, unsigned n) {
    if (n >= 10) out = decimal(out, n / 10);
    *out++ = '0' + n % 10;
    *out = 0;
    return out;
}

static int starts(const char *s, const char *prefix) {
    while (*prefix) if (*s++ != *prefix++) return 0;
    return 1;
}

static int same(const char *s, const char *t) {
    while (*s && *s == *t) { s++; t++; }
    return *s == *t;
}

static char *split(char **rest, char delimiter) {
    char *token = *rest;
    while (**rest && **rest != delimiter) ++*rest;
    if (**rest) *(*rest)++ = 0;
    return token;
}

static unsigned number(const char *s) {
    unsigned v = 0;
    for (; *s; ++s) {
        if (*s < '0' || *s > '9' || v >= 100000000) return 0;
        v = 10 * v + (*s - '0');
    }
    return v;
}

// DeviceCommandProcessor takes pointers to old ABI std::string handles. It copies
// the request synchronously. Dispose only the response it allocated.
static int command(const char *cmd, char *out, unsigned size) {
    struct { unsigned length, capacity, refs; char text[256]; } buf;
    buf.length = COPY(buf.text, cmd) - buf.text;
    buf.capacity = sizeof(buf.text) - 1;
    buf.refs = 0;
    char *request = buf.text, *empty = (char *)0x553b7238, *reply = empty;
    void **host = ROM(0x535f3000, void **, void)();
    *out = 0;
    if (!host || !host[1] || cmd[buf.length]) return 0;
    int ok = ROM(0x535f43dc, int, void *, char **, char **)(host[1], &request, &reply);
    if (!reply || reply == empty) return 0;
    unsigned len = ((unsigned *)reply)[-3];
    if (ok && len < size) append(out, reply, len + 1);
    unsigned allocator = 0;
    ROM(0x535f322c, void, void *, void *)(reply - 12, &allocator);
    return *out != 0;
}

static int ok(const char *cmd) {
    char response[32];
    return command(cmd, response, sizeof(response)) && starts(response, "ok");
}

static int active(State *s) {
    unsigned mode = GET(s->mode);
    return mode == SEARCH || mode == SETTINGS;
}

// Pin the six executable inputs from the user's 2.24.0 GR IV HDF package.
// No script from a different or incomplete card is launched.
static int check(State *s, const char *cmd, const char *digest) {
    char out[192];
    // A cold Linux command channel can return no response. Never retry a
    // different digest or launch anything before all six checks succeed.
    for (unsigned i = 0; i < 5 && active(s); ++i) {
        if (command(cmd, out, sizeof(out))) {
            if (!starts(out, digest) || out[64] != ' ') return 0;
            PUT(s->progress, GET(s->progress) + 6);
            return 1;
        }
        if (i < 4) DELAY(1000);
    }
    return 0;
}

static int verified(State *s) {
    return check(s, CHECK "AIRPROBE.BIN", "522bfcb08e941cbe6f2b633049a3caa9c48dcb060c104489768f920c28a60dcd") &&
           check(s, CHECK "GRLAIR.SH", "cb93e4924dbb83309697a4688052f4b98c48297a83c4ec59c351bfe301f4a9fc") &&
           check(s, CHECK "GRLAIRH.BIN", "68cdb86dbd207fdf7c62188941b487d931202e13c47d9210db01a2551068f2aa") &&
           check(s, CHECK "GRLRADIO.BIN", "6ca0df70925cae99d154d0aa9318a4d842351083da29acd388967090ef62fc5b") &&
           check(s, CHECK "NXPFW.BIN", "d39c3cd3e5d1c36fa04b123166c7bb3286a16bcd3ae2f3ceddd8fada14be4948") &&
           check(s, CHECK "OWLY.BIN", "8ab3ed0631941029b78ab7215b37086b2b7218441f39ffaba81a6e139b85daac");
}

static int start_task(State *s, void (*entry)(State *, void *)) {
    volatile unsigned task[14];
    for (unsigned i = 0; i < 14; ++i) task[i] = 0;
    task[0] = (uintptr_t)s;
    task[1] = 0x21003;
    task[2] = (uintptr_t)entry;
    task[3] = 0x52;
    task[5] = 0x4000;
    task[11] = 7;
    int id = ROM(0x53067644, int, volatile unsigned *)(task);
    if (id <= 0) return 0;
    if (ROM(0x530683e8, int, int, State *)(id, s) == 0) return 1;
    ROM(0x53067818, void, int)(id);
    return 0;
}

enum { RADIO_OK, RADIO_FAILED, RADIO_OFF, RADIO_ON };

static int radio_pending(State *s) {
    unsigned status = GET(s->radio);
    return status == RADIO_OFF || status == RADIO_ON;
}

static void switch_radio(State *s, void *exinf) {
    (void)exinf;
    unsigned on = GET(s->radio) == RADIO_ON;
    const char *args[2];
    args[0] = "camctl_set_wireless_setting";
    args[1] = on ? "on" : "off";
    int rc = ROM(0x5300f01c, int, int, const char **)(2, args);
    PUT(s->radio, rc == 0 ? RADIO_OK : RADIO_FAILED);
    ROM(0x53067aa0, void, void)();
}

// Do not issue a second switch (even during cleanup) while the first is pending.
static int wireless(State *s, int on) {
    if (radio_pending(s)) return 0;
    PUT(s->radio, on ? RADIO_ON : RADIO_OFF);
    if (!start_task(s, switch_radio)) {
        PUT(s->radio, RADIO_FAILED);
        return 0;
    }
    for (unsigned i = 0; i < 20; ++i) {
        DELAY(1000);
        if (!radio_pending(s)) return GET(s->radio) == RADIO_OK;
    }
    return 0;
}

static int valid_id(const char *id) {
    if (!*id || *id == '-') return 0;
    for (unsigned i = 0; id[i]; i++) {
        char c = id[i];
        if (i >= 63 || !((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == ':' || c == '.' || c == '_' || c == '-')) return 0;
    }
    return 1;
}

static int receivers(Peer peers[8], char *lines) {
    unsigned n = 0;
    while (*lines && n < 8) {
        char *name = split(&lines, '\n'), *id = split(&name, '|');
        if (!valid_id(id) || !*name) continue;
        COPY(peers[n].id, id);
        COPY(peers[n].name, name);
        n++;
    }
    return n;
}

// The companion's @DDD-FFFF-M hint prioritizes the directory. Its own pick()
// ignores the medium. Resolve the index in the published portion of its list,
// including the storage path, and refuse duplicate matches. The playback
// storage value is already the Linux suffix (0 = internal, 1 = SD).
static void hint(char *p, const State *s) {
    *p++ = '@';
    p = decimal(p, s->photo >> 16);
    *p++ = '-';
    unsigned f = s->photo & 65535;
    for (unsigned d = 1000; d; d /= 10) *p++ = '0' + (f / d) % 10;
    *p++ = '-';
    decimal(p, s->medium);
}

static int locate(const State *s, unsigned *index) {
    char cmd[256], reply[40], key[16];
    hint(key, s);
    char *p = COPY(cmd, "cd /tmp/grl_a; l=list.$(cat reading); /bin/busybox.nosuid awk -F'|' -v n=$(cat $l.n) 'NR<=n&&$2~/^\\/media\\/storage");
    *p++ = '0' + s->medium;
    p = append(p, "\\/DCIM\\/", 16);
    for (int i = 1; i <= 3; i++) *p++ = key[i];
    p = append(p, "/&&$3~/", 12);
    p = append(p, key + 5, 5);
    append(p, "$/{i=NR;c++}END{if(c==1)print i}' $l", 48);
    if (!command(cmd, reply, sizeof(reply))) return 0;
    char *line = reply;
    unsigned row = number(split(&line, '\n'));
    if (!row) return 0;
    *index = row - 1;
    return 1;
}

static void photo_args(char *p, unsigned index, unsigned format) {
    p = decimal(p, index);
    *p++ = ' ';
    decimal(p, format);
}

// Resolve the displayed DCF record afresh for each OK. The list is append-only
// during this session. Do not let the helper substitute JPG for RAW or vice versa.
static unsigned send_photo(State *s, View *v) {
    unsigned i = 0;
    while (i < v->count && !same(v->peers[i].id, s->target.id)) i++;
    if (i == v->count || !same(v->peers[i].name, s->target.name) || !valid_id(s->target.id))
        return OFFLINE;
    char cmd[128], reply[160], key[16];
    unsigned index;
    if (!locate(s, &index)) return NO_FILE;
    photo_args(COPY(cmd, AIR "photo "), index, s->format);
    if (!command(cmd, reply, sizeof(reply)) || !starts(reply, "ok ")) return NO_FILE;
    char *p = reply + 3;
    unsigned count = number(split(&p, ' '));
    char *position = split(&p, ' ');
    unsigned bytes = number(split(&p, ' '));
    char kind = *split(&p, ' ');
    char *file = split(&p, '\n');
    unsigned len = 0;
    while (file[len]) len++;
    if (index >= count || !*position || *position == '-' || number(position) != index || !bytes ||
        len < 8 || len >= 40 || !same(file + len - 4, kind == 'R' ? ".DNG" : ".JPG")) return NO_FILE;
    hint(key, s);
    for (unsigned j = 0; j < 4; j++) if (file[len - 8 + j] != key[5 + j]) return NO_FILE;
    if (kind != "JRB"[s->format]) return BAD_FORMAT;
    if (!active(s)) return CANCELLED;
    p = append(COPY(cmd, AIR "send "), s->target.id, sizeof(s->target.id));
    *p++ = ' ';
    photo_args(p, index, s->format);
    return ok(cmd) ? 0 : FAILED;
}

static int claim(State *s, unsigned value) {
    unsigned empty = IDLE;
    return __atomic_compare_exchange_n(&s->action, &empty, value, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

static void copy_view(View *dst, const View *src) {
    for (unsigned i = 0; i < sizeof(View); i++) ((uint8_t *)dst)[i] = ((const uint8_t *)src)[i];
}

// The playback timer consumes the mailbox on the UI task. No view pointers
// cross to the worker and there are no queued callbacks after playback ends.
static void publish(State *s, const View *v, unsigned action) {
    if (!action && !claim(s, WRITING)) return;
    copy_view(&s->update, v);
    PUT(s->action, POSTED);
}

static const char *result(State *s, unsigned r) {
    if (r == DELIVERED) return TR("Delivered", "发送成功");
    if (r == DECLINED) return TR("Declined", "对方已拒绝");
    if (r == FAILED) return TR("Send failed", "发送失败");
    if (r == UNREACHABLE) return TR("Cannot connect", "无法连接设备");
    if (r == INTERRUPTED) return TR("Upload interrupted", "传输中断");
    if (r == PACK_FAILED) return TR("Cannot pack photo", "照片打包失败");
    if (r == TIMEOUT) return TR("No answer", "对方未响应");
    if (r == CANCELLED) return TR("Cancelled", "已取消");
    if (r == NO_FILE) return TR("Photo unavailable", "无法读取当前照片");
    if (r == OFFLINE) return TR("Device offline", "设备已离线");
    if (r == BAD_FORMAT) return TR("Format unavailable", "当前照片无所选格式");
    return NULL;
}

// The companion starts asynchronously. Do not tear down while its background
// initializer is still changing the wireless firmware path or starting BLE.
static const char *wait_phase(State *s, const char *phase, unsigned seconds) {
    char line[192];
    while (seconds--) {
        if (command("cat /tmp/grl_a/st", line, sizeof(line))) {
            if (starts(line, phase)) return NULL;
            if (starts(line, "P=fail C=11")) return TR("SD files (11)", "投送文件缺失 11");
            if (starts(line, "P=fail C=21")) return TR("Radio FW (21)", "无线固件异常 21");
            if (starts(line, "P=fail C=22")) return TR("Radio (22)", "无线接口异常 22");
            if (starts(line, "P=fail")) return TR("AWDL failed (23)", "AWDL启动失败 23");
        }
        DELAY(1000);
    }
    return TR("Start timeout", "投送启动超时");
}

static unsigned preferred_channel(void) {
    char reply[16];
    return command("cat " CARD "LASTCH.TXT", reply, sizeof(reply)) &&
           (same(reply, "44") || same(reply, "44\n")) ? 44 : 149;
}

static const char *radio_up(State *s, unsigned channel) {
    if (!(channel == 149 ? ok(AIR "up 'GR IV' 149") : ok(AIR "up 'GR IV' 44")))
        return TR("Radio failed", "无线启动失败");
    return wait_phase(s, "P=search", 45);
}

static const char *transfer(State *s, View *v) {
    char response[1536];
    while (active(s)) {
        unsigned action = GET(s->action);
        if (action == POSTED) { DELAY(50); continue; }
        if (action == RESCAN || action == TUNE) {
            unsigned ch = action == RESCAN ? v->channel :
                          s->requested ? s->requested : preferred_channel();
            PUT(s->progress, 25);
            // A manual scan must discard stale endpoints even on a fixed channel.
            if (action == RESCAN || ch != v->channel) {
                const char *error = radio_up(s, ch);
                if (error) return error;
                v->channel = ch;
                v->count = 0;
            }
            PUT(s->progress, 100);
        }
        // Retry only the status read. Restarting the radio again can discard
        // new results, and a previous failed poll must not swallow a key.
        unsigned failures = 0;
        while (!command("cat /tmp/grl_a/st /tmp/grl_a/ct /tmp/grl_a/ls", response, sizeof(response))) {
            if (++failures >= 5) return TR("Connection lost", "连接中断");
            DELAY(1000);
            if (!active(s)) return NULL;
        }
        char *lines = response, *fields = split(&lines, '\n'), *phase = split(&fields, ' ');
        unsigned r = 0;
        v->sent = v->total = v->result = 0;
        while (*fields) {
            char *token = split(&fields, ' ');
            if (starts(token, "R=")) r = number(token + 2);
            if (starts(token, "S=")) v->sent = number(token + 2);
            if (starts(token, "T=")) v->total = number(token + 2);
        }
        if (!active(s)) break;
        if (same(phase, "P=search")) {
            // R stays set across polls. Announce it only on a busy -> ready edge.
            if (v->busy) v->result = r ? r : FAILED;
            v->busy = READY;
            if (*lines == '#') split(&lines, '\n');
            v->count = receivers(v->peers, lines);
            if (action == SEND) {
                v->result = send_photo(s, v);
                if (!v->result) v->busy = CONNECTING;
            }
        } else if (same(phase, "P=connect") || same(phase, "P=pack") ||
                   same(phase, "P=wait") || same(phase, "P=send")) {
            v->busy = same(phase, "P=connect") ? CONNECTING : same(phase, "P=pack") ? PACKING :
                      same(phase, "P=wait") ? WAITING : UPLOADING;
            if (action == CANCEL) ok(AIR "cancel");
        } else return TR("AirDrop stopped", "投送已停止");
        publish(s, v, action);
        for (unsigned i = 0; i < (v->busy ? 3u : 10u) && active(s); ++i) {
            unsigned a = GET(s->action);
            if (a == SEND || a == CANCEL || a == TUNE || a == RESCAN) break;
            DELAY(100);
        }
    }
    return NULL;
}

// Each command must fit DeviceCommandProcessor's 256-byte buffer. Diagnostics
// are best effort, and never gate startup, cancellation or wireless cleanup.
#define SNAPSHOT(cmd) do { \
    static const char line[] = "cd /tmp/grl_a && { PATH=$PATH:/tmp/grl_bin; " cmd "; } >>up.out 2>&1; echo ok"; \
    _Static_assert(sizeof(line) <= 256, "AirDrop diagnostic command too long"); \
    ok(line); \
} while (0)

static void radio_stats(void) {
    SNAPSHOT("echo rtap $(cut -d' ' -f1 /proc/uptime); "
             "for i in rx_packets tx_packets rx_errors tx_errors rx_dropped tx_dropped; do "
             "echo $i $(cat /sys/class/net/rtap/statistics/$i); done");
}

static void discovery_log(void) {
    // Snapshot before down clears ls, stops the radio and removes rtap.
    SNAPSHOT("echo '-- GR Mod discovery'; cat st channel; "
             "for i in mlan0 rtap awdl0; do echo $i $(cat /sys/class/net/$i/operstate); done; "
             "wc -l peers found.raw ls");
    radio_stats();
    SNAPSHOT("echo '-- driver netmon readback'; ./AIRPROBE priv mlan0 netmon; "
             "for i in rtap mlan0; do echo $i; /usr/sbin/iw dev $i info 2>&1 | grep -Ei 'channel|failed|error'; done");
    SNAPSHOT("echo '-- peer RSSI'; "
             "if grep -qi rssi radio.out; then grep -i rssi radio.out | tail -n 4 | cut -c1-360; else echo unavailable; fi");
    SNAPSHOT("echo '-- WLAN kernel'; dmesg | grep -Ei 'wlan|mlan|moal|rtap|netmon|radiotap|sdio|cfg80211' | tail -n 10 | cut -c1-180");
    SNAPSHOT("echo receivers $(grep -c '\"event\":\"receiver\"' found.raw); "
             "echo '-- BLE commands'; echo AIRPROBE pid $(pidof AIRPROBE); tail -n 32 adv.out");
}

static const char *session(State *s, View *v) {
    char response[48];
    if (!active(s)) return NULL;
    if (!verified(s)) return active(s) ? TR("Check SD files", "请检查存储卡上的投送文件") : NULL;
    if (!active(s)) return NULL;
    char init[96];
    hint(COPY(init, "sh " CARD "GRLAIR.SH init "), s);
    if (!command(init, response, sizeof(response)) ||
        (!starts(response, "ok 10 0") && !starts(response, "ok 10 1"))) {
        // The reply may be lost after the async initializer has started.
        if (command("cat /tmp/grl_a/st", response, sizeof(response)) &&
            (starts(response, "P=prep") || starts(response, "P=ready"))) {
            wait_phase(s, "P=ready", 60);
            PUT(s->progress, CLEANUP + 30);
            if (!ok(AIR "down")) return TR("Restart camera", "无线恢复失败，请重启相机");
        }
        return active(s) ? TR("SD init failed", "初始化失败") : NULL;
    }
    int was_on = response[6] == '1', changed = 0, started = 0;
    const char *error = wait_phase(s, "P=ready", 60);
    if (!error && active(s)) {
        v->channel = s->manual ? s->manual : preferred_channel();
        PUT(s->progress, 45);
        changed = 1;
        if (was_on && !wireless(s, 0)) error = TR("Wi-Fi off failed", "关闭无线失败");
        PUT(s->progress, 60);
        if (!error && active(s) && !wireless(s, 1)) error = TR("Wi-Fi on failed", "开启无线失败");
        if (!error && active(s)) {
            PUT(s->progress, 80);
            error = radio_up(s, v->channel);
            if (!error) {
                started = 1;
                PUT(s->progress, 100);
                radio_stats();
                error = transfer(s, v);
            }
        }
    }
    PUT(s->progress, CLEANUP + 10);
    if (v->busy) ok(AIR "cancel");
    if (started) discovery_log();
    PUT(s->progress, CLEANUP + 30);
    int restored = ok(AIR "down");
    PUT(s->progress, CLEANUP + 55);
    if (changed) {
        if (!wireless(s, 0)) restored = 0;
        PUT(s->progress, CLEANUP + 80);
        if (was_on && !wireless(s, 1)) restored = 0;
    }
    if (!restored) return TR("Restart camera", "无线恢复失败，请重启相机");
    return active(s) ? error : NULL;
}

static void worker(State *s, void *exinf) {
    (void)exinf;
    View v;
    for (unsigned i = 0; i < sizeof(View); ++i) ((volatile uint8_t *)&v)[i] = 0;
    s->failure = session(s, &v);
    PUT(s->running, 0);
    ROM(0x53067aa0, void, void)();
}

static unsigned now(void) {
    void **holder = ROM(0x5391aaa0, void **, void)();
    // The 27 MHz hardware counter counts down. Unsigned deltas handle wrap.
    return holder && holder[3] ? 0u - ROM(0x5391d79c, unsigned, void *)(holder[3]) : 0;
}

static int single(const State *s) {
    if (!s->page || *(unsigned *)(s->page + 0x124) != SINGLE) return 0;
    volatile uint32_t *q = QUEUE(APP());
    if (!q) return 0;
    unsigned id = *q;
    if (id == 0x04000000) {
        void *model = ROM(0x53240fa0, void *, void *)(APP());
        id = ROM(0x5326276c, unsigned, void *)(model);
    }
    return id == SINGLE;
}

static void invalidate(State *s) {
    s->dirty = 1;
    void *root = *(void **)(s->page + 0x15c);
    if (root) ROM(0x535ad5f4, void, void *)(root);
}

static void change(State *s, unsigned mode) {
    s->since = now();
    PUT(s->mode, mode);
    invalidate(s);
}

void air_exit(State *s) {
    if (s->mode != CLOSED) invalidate(s);
    PUT(s->mode, CLOSED);
    s->page = NULL;
    s->consume_release = 0;
}

// Same displayed-file record used by MediaModel::RequestProtectSingle.
// Never associate a pending in-memory preview with the previous DCF record.
static int current(State *s, int bind) {
    if (s->pending && s->pending(0, 0)) return -1;
    const uint8_t *file = ROM(0x532418a4, const uint8_t *, void *)(APP());
    if (!file[0]) return -1;
    // Match the single-playback storage icon (0x5319451c -> 0x533a81d4).
    // DriveModel's C:/I: enum has the opposite order.
    void *model = ROM(0x53241240, void *, void *)(APP());
    unsigned medium = ROM(0x5329ef54, unsigned, void *)(model);
    if (file[0x12] > 4 || medium > 1) return 0;
    unsigned folder = *(const uint16_t *)(file + 14), number = *(const uint16_t *)(file + 16);
    if (folder < 100 || folder > 999 || !number || number > 9999) return 0;
    unsigned photo = (folder << 16) | number;
    if (bind) { s->photo = photo; s->medium = medium; }
    return s->photo == photo && s->medium == medium;
}

static void begin(State *s) {
    for (unsigned i = 0; i < sizeof(View); ++i) ((volatile uint8_t *)&s->display)[i] = 0;
    s->selected = s->search_seconds = s->empty_seconds = s->lost = s->retry = 0;
    s->cancel = s->browsing = 0;
    s->notice = s->failure = NULL;
    s->shown = 0;
    PUT(s->progress, 0);
    PUT(s->action, IDLE);
    PUT(s->running, 1);
    change(s, SEARCH);
    if (!start_task(s, worker)) {
        PUT(s->running, 0);
        s->failure = TR("Task failed", "无法启动投送");
        change(s, ERROR);
    }
}

static void settings(State *s, unsigned mode) {
    s->row = 0;
    s->draft_format = s->format;
    s->draft_manual = s->manual == 149 ? 1 : s->manual == 44 ? 2 : 0;
    s->notice = NULL;
    change(s, mode);
}

static void flash(State *s, const char *message) {
    s->notice = message;
    s->flash_at = now();
    s->flash_ms = 3000;
    invalidate(s);
}

static int tune(State *s, unsigned channel) {
    s->requested = channel;
    if (!claim(s, TUNE)) return 0;
    s->empty_seconds = s->retry = 0;
    s->notice = NULL;
    s->shown = 0;
    invalidate(s);
    return 1;
}

// Refresh AppShutDownModel's two activity timestamps on the UI task only.
static void keep_awake(void) {
    uint8_t *model = ROM(0x53240ee0, uint8_t *, void *)(APP());
    if (model) {
        ROM(0x53909b08, int, void *)(model + 0x20);
        ROM(0x53909b08, int, void *)(model + 0x28);
    }
}

// Match both the address and the displayed name across list reorderings.
// A new receiver occupying the previous row must not inherit a send.
static void refresh(State *s) {
    View *v = &s->display, *next = &s->update;
    unsigned i = 0;
    if (s->selected < v->count) {
        const Peer *selected = &v->peers[s->selected];
        while (i < next->count && (!same(selected->id, next->peers[i].id) ||
                                   !same(selected->name, next->peers[i].name))) i++;
        if (i == next->count) {
            s->lost = 1;
            s->retry = 0;
            if (!next->result && s->mode == SEARCH) flash(s, result(s, OFFLINE));
        }
    }
    s->selected = i < next->count ? i : 0;
    if (next->result) {
        s->search_seconds = 0;
        s->retry = !s->lost && (next->result == DECLINED || next->result == TIMEOUT ||
                               next->result == FAILED || next->result == UNREACHABLE);
        flash(s, result(s, next->result));
        if (next->result == DELIVERED) s->flash_ms = 1000;
    }
    if (next->count || next->channel != v->channel) s->empty_seconds = 0;
    copy_view(v, next);
    PUT(s->action, IDLE);
    invalidate(s);
}

// Runs from the single-picture controller's 100 ms timer, on the UI task.
void air_tick(State *s) {
    if (!s->mode) return;
    if (!single(s)) { s->consume_release = 0; change(s, CLOSED); return; }
    unsigned time = now(), elapsed = time - s->since;
    if (s->mode == RESTORED) {
        if (elapsed >= 1000 * MS) change(s, CLOSED);
        return;
    }
    if (s->mode == ERROR || s->mode == SETUP) return;
    if (s->mode == SAVING) {
        int found = current(s, 1);
        if (found == 1) begin(s);
        else if (!found || elapsed >= 30000u * MS) {
            s->failure = result(s, NO_FILE);
            change(s, ERROR);
        }
        return;
    }
    if (!GET(s->running)) {
        change(s, s->failure ? ERROR : RESTORED);
        return;
    }
    unsigned progress = GET(s->progress);
    unsigned action = GET(s->action);
    if ((action == TUNE || action == RESCAN) && progress == 100) progress = s->shown;
    if (s->shown != progress) { s->shown = progress; invalidate(s); }
    View *v = &s->display;
    if (elapsed >= 1000 * MS) {
        unsigned seconds = elapsed / (1000 * MS);
        s->since += seconds * (1000 * MS);
        keep_awake();
        if (v->channel && !v->busy) {
            s->search_seconds += seconds;
            if (!v->count && s->mode == SEARCH && action != RESCAN && action != TUNE)
                s->empty_seconds += seconds;
        }
    }
    if (s->mode == RESTORING || progress >= CLEANUP) return;
    if (GET(s->action) == POSTED) refresh(s);
    if (s->cancel && GET(s->action) == IDLE) {
        if (!v->busy || claim(s, CANCEL)) s->cancel = 0;
    }
    if (s->notice && now() - s->flash_at >= s->flash_ms * MS)
        flash(s, NULL);
    if (s->retry && current(s, 0) != 1) { s->retry = 0; invalidate(s); }
    if (v->busy || GET(s->action) != IDLE) return;
    if (s->search_seconds >= 600) change(s, RESTORING);
    else if (s->mode == SEARCH && !s->manual && !v->count && s->empty_seconds >= 12)
        tune(s, v->channel == 149 ? 44 : 149);
}

static void choose(State *s, unsigned key) {
    View *v = &s->display;
    if (s->mode == ERROR || s->mode == SAVING) {
        if (key == KEY_MENU || (key == OK && s->mode == ERROR)) change(s, CLOSED);
        return;
    }
    if (s->mode == RESTORING || s->mode == RESTORED) return;
    if (s->mode != SETUP) {
        int sendable = v->channel && !v->busy && v->count && !s->lost;
        if (GET(s->action) == POSTED) refresh(s);
        if (!GET(s->running) || GET(s->progress) >= CLEANUP) return;
        if (s->mode == SEARCH && key == OK && !sendable) return;
    }
    s->search_seconds = 0;
    if (s->mode == SETUP || s->mode == SETTINGS) {
        unsigned cold = s->mode == SETUP;
        if (key == KEY_MENU) { change(s, cold ? CLOSED : SEARCH); return; }
        if (key == UP || key == DOWN) s->row ^= 1;
        if (key == LEFT || key == RIGHT) {
            unsigned dir = key == RIGHT ? 1 : 2;
            if (!s->row) s->draft_format = (s->draft_format + dir) % 3;
            else s->draft_manual = (s->draft_manual + dir) % 3;
        }
        if (key == OK) {
            unsigned channel = s->draft_manual == 1 ? 149 : s->draft_manual ? 44 : 0;
            if (!cold && s->manual != channel && !tune(s, channel)) return;
            if (s->format != s->draft_format) s->retry = 0;
            s->format = s->draft_format;
            s->manual = channel;
            if (cold) {
                int found = current(s, 1);
                if (found == 1) begin(s);
                else change(s, SAVING);
            } else change(s, SEARCH);
        }
        invalidate(s);
        return;
    }
    if (key == KEY_MENU) {
        if (v->busy || GET(s->action) == SEND) {
            if (!claim(s, CANCEL)) s->cancel = 1;
        } else change(s, RESTORING);
        return;
    }
    if (!v->channel || v->busy || GET(s->action) != IDLE) return;
    if (key == FN) {
        if (claim(s, RESCAN)) {
            // Clear only UI-owned state. Keep the photo index, format and radio session.
            s->selected = v->count = s->empty_seconds = s->lost = s->retry = 0;
            s->notice = NULL;
            s->shown = 0;
            invalidate(s);
        }
        return;
    }
    if (key == DISP) { settings(s, SETTINGS); return; }
    if (!v->count) return;
    if (key == UP || key == DOWN) {
        if (s->lost) s->selected = key == UP ? v->count - 1 : 0;
        else s->selected = (s->selected + (key == UP ? v->count - 1 : 1)) % v->count;
        s->lost = s->retry = 0;
        s->notice = NULL;
    } else if (key == OK && !s->lost) {
        if (current(s, 1) != 1) { flash(s, result(s, NO_FILE)); return; }
        Peer *target = &v->peers[s->selected];
        COPY(s->target.id, target->id);
        COPY(s->target.name, target->name);
        if (claim(s, SEND)) { s->notice = NULL; s->retry = 0; }
    }
    invalidate(s);
}

typedef struct { uint8_t type; unsigned count; } Switch;
typedef struct { uint16_t key; Switch *data; } Event;

int air_key(State *s, const Event *e) {
    unsigned key = e->key;
    if (key > 37 || !single(s) || !e->data) return 0;
    int press = e->data->type == 2 && !e->data->count;
    if (key == OK) {
        if (!press) {
            int handled = s->consume_release || s->mode;
            if (e->data->type == 1) s->consume_release = 0;
            return handled;
        }
        if (!s->mode) {
            if (GET(s->running) || radio_pending(s)) return 1;
            if (!current(s, 1)) return 0;
            s->consume_release = 1;
            s->format = s->manual = 0;
            settings(s, SETUP);
            return 1;
        }
        s->consume_release = 1;
    }
    if (!s->mode) return 0;
    if (key == LEFT || key == RIGHT) {
        // Let the factory single-picture controller handle the entire navigation
        // gesture, including repeat and release. Rebind to its DCF record on OK.
        if (press) {
            unsigned a = GET(s->action);
            s->browsing = s->mode == SEARCH && s->display.channel && !s->display.busy &&
                          (a == IDLE || a == POSTED) && GET(s->progress) < CLEANUP;
        }
        if (s->browsing) {
            if (press) {
                s->search_seconds = s->retry = 0;
                flash(s, NULL);
            }
            if (e->data->type == 1) s->browsing = 0;
            return 0;
        }
    }
    if (key == FN || key == DISP || key == KEY_MENU || (key >= OK && key <= RIGHT)) {
        if (press) choose(s, key);
        return 1;
    }
    if (key >= 31 && key <= 37) return 1;
    return 0;
}

void air_enter(State *s, uint8_t *page, unsigned (*pending)(unsigned, unsigned), Layout layout) {
    void *spec = ROM(0x53242154, void *, void *)(APP());
    if (ROM(0x533f26e4, unsigned, void *)(spec) != 1) return;
    s->page = page;
    s->pending = pending;
    s->layout = layout;
    unsigned lang = ROM(0x535963f0, unsigned, unsigned)(*(uint8_t *)(0x550832a8 + 0x14ef));
    s->chinese = lang == 19;
}

static unsigned utf16(uint16_t *text, const char *value, unsigned limit) {
    unsigned n = 0;
    const unsigned char *s = (const unsigned char *)value;
    while (*s && n < limit) {
        unsigned c = *s++;
        if (c >= 128) {
            unsigned extra = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : 1;
            if (c < 0xc2 || c > 0xf4) break;
            c &= 0x3f >> extra;
            unsigned min = extra == 1 ? 128 : extra == 2 ? 2048 : 65536;
            while (extra && (*s & 0xc0) == 0x80) {
                c = (c << 6) | (*s++ & 63);
                extra--;
            }
            if (extra || c < min || c > 0xffff || (c >= 0xd800 && c <= 0xdfff)) c = '?';
        }
        text[n++] = c < 32 ? ' ' : c;
    }
    if (*s && n == limit) text[n - 1] = 0x2026;
    text[n] = 0;
    return n + 1;
}

// Build the stock PlaybackOperationModeSelect root and list only.
// Never instantiate its controller, register an observer or dispatch a delete.
static void create_popup(State *s) {
    const unsigned (*native)[6] = (void *)0x53dd59d8;
    unsigned specs[2][6];
    for (unsigned i = 0; i < 6; ++i) {
        specs[0][i] = native[0][i];
        specs[1][i] = native[36][i];
    }
    ROM(0x53184428, void, void *, void **, void *, unsigned)(NULL, s->views, specs, 2);
    void *list = s->views[1];
    ROM(0x535946a4, void, void *, unsigned)(list, 0);
    ROM(0x5359453c, void, void *, void *, unsigned, unsigned)(list, (void *)0x53b747a8, 5, 58);
    ROM(0x53595818, void, void *, unsigned)(list, 16);
    ROM(0x53595824, void, void *, unsigned)(list, 16);
}

static void add(State *s, Rows *rows, const char *value) {
    unsigned i = rows->count++;
    Label *label = &s->labels[i];
    label->data = label->text;
    label->lines = 1;
    label->units = utf16(label->text, value, 16);
    rows->ids[i] = 1550 + i;
}

static const char *format_name(unsigned format) {
    return format == 2 ? "JPG+RAW" : format ? "RAW" : "JPG";
}

static void setting(State *s, Rows *rows, const char *name, const char *value) {
    char line[40];
    char *p = COPY(line, name);
    p = append(p, "  < ", 5);
    p = append(p, value, 8);
    append(p, " >", 3);
    add(s, rows, line);
}

static void update_popup(State *s, int selectable) {
    View *v = &s->display;
    Rows rows = { .visible = 1 };
    if (s->mode == SETUP || s->mode == SETTINGS) {
        setting(s, &rows, TR("Type", "格式"), format_name(s->draft_format));
        setting(s, &rows, TR("Channel", "信道"), s->draft_manual == 1 ? "149" :
                s->draft_manual ? "44" : TR("Auto", "自动"));
        rows.selected = s->row;
    } else {
        unsigned first = s->selected < 5 ? 0 : s->selected - 4;
        rows.selected = s->selected - first;
        for (unsigned i = first; i < v->count && rows.count < 5; ++i)
            add(s, &rows, v->peers[i].name);
    }
    Popup popup;
    popup.list = s->views[1];
    popup.kind = popup.preserve = 0;
    popup.mode = 2;
    for (unsigned i = 0; i < rows.count; ++i) {
        void *item = ROM(0x5359468c, void *, void *, unsigned)(popup.list, i);
        ROM(0x535a1a60, void, void *, unsigned)(item, 0x328);
    }
    s->layout(&popup, &rows);
    // Native cursor visibility also restores the unselected text colour.
    ROM(0x53594768, void, void *, unsigned)(popup.list, selectable);
    ROM(0x53594884, void, void *, unsigned)(popup.list, 0);
    s->dirty = 0;
}

// Native 720 x 480 playback canvas, using the same draw requests as the
// factory StringView, bitmap key guides and Fn list. Text is drawn synchronously.
typedef struct { void *surface; unsigned x, y, w, h; } Box;
#define FACTORY() ROM(0x5323ddf8, void *, void)()
static void fill(void *surface, unsigned x, unsigned y, unsigned w, unsigned h, unsigned color) {
    struct { Box box; unsigned color; } req = {{surface, x, y, w, h}, color};
    void *draw = ROM(0x5323df70, void *, void *)(FACTORY());
    ROM(0x5323e7c8, void, void *, void *)(draw, &req);
}

static void text(void *surface, unsigned x, unsigned y, unsigned width, const char *value) {
    uint16_t buf[32];
    struct {
        Box box;
        unsigned clip[4], style, pad;
        uint16_t gap;
        uint8_t units, lines;
        uint16_t *data;
        unsigned flags;
    } req = {{surface, x, y, width, 40}, {x, y, width, 40}, 0x221f13, 0,
             0, utf16(buf, value, 30), 1, buf, 0};
    _Static_assert(offsetof(__typeof__(req), data) == 48, "StringView data");
    void *draw = ROM(0x5323dfa8, void *, void *)(FACTORY());
    ROM(0x5323ee78, void, void *, void *)(draw, &req);
}

enum { ICON_MENU = 511, ICON_OK = 514, ICON_DISP = 542 };
static void guide(void *surface, unsigned x, unsigned icon, const char *value) {
    unsigned w = icon == ICON_OK ? 40 : 50;
    struct { Box box; unsigned clip[4], icon, flags; } req =
        {{surface, x, 435, w, 40}, {x, 435, w, 40}, icon, 0};
    void *draw = ROM(0x5323e01c, void *, void *)(FACTORY());
    ROM(0x53240640, void, void *, void *)(draw, &req);
    text(surface, x + w, 435, 720 - x - w, value);
}

void air_draw(void *root, void *surface, State *s) {
    if (!s->mode || !s->page || root != *(void **)(s->page + 0x15c)) {
        ROM(0x53593c54, void, void *, void *)(root, surface);
        return;
    }
    View *v = &s->display;
    unsigned action = GET(s->action);
    int setup = s->mode == SETUP || s->mode == SETTINGS;
    int cleanup = s->mode == RESTORING || (active(s) && s->shown >= CLEANUP);
    int scanning = action == TUNE || action == RESCAN;
    int list = s->mode == SEARCH && v->count && !cleanup && !scanning;
    const char *status = NULL;
    unsigned pct = 0, progress = 0, cancel = 0;
    if (s->mode == ERROR) status = s->failure;
    else if (s->mode == RESTORED) status = TR("AirDrop closed", "已退出隔空投送");
    else if (cleanup) {
        status = TR("Restoring Wi-Fi", "正在恢复无线连接");
        progress = 1;
        pct = s->shown >= CLEANUP ? s->shown - CLEANUP : 0;
    } else if (s->mode == SAVING) {
        status = TR("Saving photo", "照片保存中");
        cancel = 1;
    } else if (!setup) {
        if (!v->channel || scanning) {
            status = action == RESCAN ? TR("Rescanning", "正在重新搜索") :
                action == TUNE ? TR("Switching channel", "正在切换信道") :
                s->shown < 45 ? TR("Checking card", "正在检查存储卡") : TR("Starting Wi-Fi", "正在开启无线");
            progress = cancel = 1;
            pct = s->shown;
        } else if (v->busy || action == SEND) {
            cancel = 1;
            if (v->busy == UPLOADING) {
                status = TR("Sending", "正在发送");
                progress = 1;
                if (v->total) pct = v->sent >= v->total ? 100 :
                    (v->sent / 32) * 100 / ((v->total + 31) / 32);
            } else status = action == SEND ? TR("Reading photo", "正在读取照片") :
                            v->busy == CONNECTING ? TR("Connecting", "正在连接设备") :
                            v->busy == PACKING ? TR("Packing photo", "正在打包照片") :
                            TR("Waiting for reply", "等待对方接受");
        } else if (s->notice) status = s->notice;
        else if (!v->count) status = TR("Searching...", "正在搜索设备");
        else if (s->lost) status = TR("Select device", "请重新选择设备");
    }
    int rescan = s->mode == SEARCH && !cleanup && !scanning && v->channel && !v->busy &&
                 action != SEND;
    void **views = (void **)(s->page + 0x15c);
    for (unsigned i = 2; i <= 11; ++i) {
        if ((i == 2 && (setup || list)) || i == 10 || (i == 11 && (status || rescan)) || !views[i]) continue;
        void **vt = *(void ***)views[i];
        ROM(vt[0x4c / 4], void, void *, void *)(views[i], surface);
    }
    if (setup || list) {
        text(surface, 10, 0, 266, setup ? TR("Settings", "投送设置") : TR("Devices", "设备列表"));
        if (!s->views[0]) create_popup(s);
        int locked = list && (v->busy || action == SEND);
        if (s->dirty) update_popup(s, setup || (!locked && !s->lost));
        void *group = s->views[0];
        ROM(0x535ab778, void, void *)(group);
        ROM(0x535acd00, void, void *)(group);
        ROM(0x535ad324, void, void *)(group);
        ROM(0x53593c54, void, void *, void *)(group, surface);
        if (locked) {
            // Mark the pinned receiver on the left edge of its native row.
            const unsigned *bounds = (const unsigned *)((uint8_t *)s->views[1] + 0x64);
            unsigned row = s->selected < 5 ? s->selected : 4;
            unsigned y = bounds[1] + 60 * row;
            if (bounds[0] <= 716 && y <= 422) fill(surface, bounds[0], y, 4, 58, 9);
        }
    }
    if (status) {
        fill(surface, 0, 430, 720, 50, 16);
        if (progress) {
            char line[80];
            char *p = COPY(line, status);
            p = append(p, "  ", 3);
            append(decimal(p, pct), "%", 2);
            text(surface, 12, 435, cancel ? 510 : 700, line);
            if (pct) fill(surface, 0, 476, 720 * pct / 100, 4, 9);
        } else text(surface, 12, 435, rescan ? 340 : cancel || s->mode == ERROR || s->retry ? 510 : 700, status);
        if (rescan) text(surface, 356, 435, 172, TR("Fn Scan", "Fn 重搜"));
        if (cancel) guide(surface, 536, ICON_MENU, TR("Cancel", "取消"));
        else if (s->mode == ERROR) guide(surface, 568, ICON_OK, TR("OK", "确定"));
        else if (s->retry) guide(surface, 568, ICON_OK, TR("Retry", "重发"));
        else if (s->mode == SEARCH && (!v->count || s->lost)) guide(surface, 532, ICON_DISP, TR("Setup", "设置"));
    } else if (setup) {
        guide(surface, 344, ICON_MENU, TR("Back", "返回"));
        guide(surface, 568, ICON_OK, TR("OK", "确定"));
    } else if (list) {
        text(surface, 10, 435, 218, TR("Fn Rescan", "Fn 重新搜索"));
        text(surface, 232, 435, 160, format_name(s->format));
        guide(surface, 396, ICON_DISP, TR("Setup", "设置"));
        guide(surface, 568, ICON_OK, s->retry ? TR("Retry", "重发") : TR("Send", "发送"));
    }
}
