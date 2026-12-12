/*
 * Offline driver for the AERO JSONdump feed (feed.c).
 *
 * Builds against either the current tree or a base commit (-DHAVE_META
 * only for trees that have aero_message_set_acars_meta), so the runner can
 * diff the two outputs byte for byte. Records go through the real
 * feed_aero_message() path: JSONdump over UDP and legacy JAERO text
 * format over UDP, both received on loopback. Clocks are pinned with
 * -Wl,--wrap=clock_gettime,--wrap=time.
 *
 * libacars fixtures are parsed with the same call, direction mapping,
 * emit gate and aero_message_t population as jaero_acars_data_cb() in
 * main.c (kept in sync by hand; see populate()).
 *
 * Output: one block per fixture
 *   == <name>
 *   JSON <record>            (or "JSON (none)")
 *   JAERO <legacy text>      (\n, \t, \\ escaped)
 *   POS <src> lat= lon= alt= | POS none | POS adsc (...)   (libacars fixtures)
 *   FPN learned=<n>          (H1 FPN messages, as main.c harvests them)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <math.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include <libacars/libacars.h>
#include <libacars/acars.h>
#include <libacars/arinc.h>
#include <libacars/adsc.h>
#include <libacars/cpdlc.h>
#include <libacars/reassembly.h>
#include <libacars/vstring.h>
#include <libacars/version.h>

#include <dlfcn.h>
#include <stdarg.h>

#include "feed.h"
#include "acars_position.h"
#include "learned_waypoints.h"
#include "fixtures.h"

/* Globals feed.c expects from main.c / options.c */
int feed_enabled = 0;
int jaero_format_enabled = 1;
char *jaero_format_host = "127.0.0.1";
int jaero_format_port = 0;
char *satellite_name = "TEST";
char *station_id = "TEST-STATION";
char *udp_hosts[4] = {"127.0.0.1"};
int udp_ports[4];
int udp_count = 1;

/* Pinned clocks: 2026-01-02T03:04:05.678901Z */
#define FIXED_SEC 1767323045L
int __real_clock_gettime(clockid_t, struct timespec *);
int __wrap_clock_gettime(clockid_t c, struct timespec *ts) {
    (void)c;
    ts->tv_sec = FIXED_SEC;
    ts->tv_nsec = 678901000L;
    return 0;
}
time_t __wrap_time(time_t *t) {
    if (t) *t = FIXED_SEC;
    return FIXED_SEC;
}

static int json_sock, jaero_sock;

static int bind_loopback(int *port) {
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (s < 0 || bind(s, (struct sockaddr *)&a, sizeof(a)) != 0) {
        perror("bind");
        exit(2);
    }
    socklen_t l = sizeof(a);
    getsockname(s, (struct sockaddr *)&a, &l);
    *port = ntohs(a.sin_port);
    int rcv = 1 << 20;
    setsockopt(s, SOL_SOCKET, SO_RCVBUF, &rcv, sizeof(rcv));
    struct timeval tv = {0, 300000};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    return s;
}

/* Receive one datagram. Returns its full length on the wire (MSG_TRUNC),
 * -1 if none arrived. Never treats the payload as a C string: callers
 * get the byte count and must validate the bytes themselves. */
static int recv_one(int s, char *buf, int cap) {
    ssize_t n = recv(s, buf, (size_t)cap - 1, MSG_TRUNC);
    if (n < 0) return -1;
    buf[n < cap - 1 ? n : cap - 1] = '\0';
    return (int)n;
}

static void fail_setup(const char *fmt, ...) __attribute__((format(printf, 1, 2), noreturn));
static void fail_setup(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fputs("FIXTURE-SETUP-ERROR: ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
    fflush(stdout);
    exit(3);
}

/* Print a JSON datagram losslessly or flag it. A valid record contains no
 * NUL and no raw line break, so the printed line plus JSONLEN (the exact
 * received byte count) reconstructs the datagram exactly; the checker
 * compares the two. */
static void print_json_datagram(const char *buf, int n, int cap) {
    if (n < 0) { printf("JSON (none)\n"); return; }
    if (n > cap - 1) {
        printf("JSON (invalid: %d-byte datagram larger than the receive buffer)\n", n);
        return;
    }
    const char *nul = memchr(buf, '\0', (size_t)n);
    if (nul) {
        printf("JSON (invalid: NUL byte at offset %d of %d)\n", (int)(nul - buf), n);
        return;
    }
    if (memchr(buf, '\n', (size_t)n) || memchr(buf, '\r', (size_t)n)) {
        printf("JSON (invalid: line break in %d-byte datagram)\n", n);
        return;
    }
    fputs("JSON ", stdout);
    fwrite(buf, 1, (size_t)n, stdout);
    printf("\nJSONLEN %d\n", n);
}

#ifdef SELFTEST_TRAILING_NUL
/* Self-test only (selftest.sh): reproduce the review's wire mutation by
 * sending the ul_sublabel_mfi JSON record with one trailing NUL byte. */
ssize_t __real_sendto(int, const void *, size_t, int, const struct sockaddr *, socklen_t);
ssize_t __wrap_sendto(int fd, const void *b, size_t len, int fl,
                      const struct sockaddr *to, socklen_t tl) {
    static char tmp[70000];
    if (len < sizeof(tmp) - 1 && memmem(b, len, "\"msg_text\":\"FREE TEXT\"", 22)) {
        memcpy(tmp, b, len);
        tmp[len] = '\0';
        return __real_sendto(fd, tmp, len + 1, fl, to, tl) - 1;
    }
    return __real_sendto(fd, b, len, fl, to, tl);
}
#endif

static void print_escaped(const char *s, int n) {
    for (int i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '\n') fputs("\\n", stdout);
        else if (c == '\t') fputs("\\t", stdout);
        else if (c == '\\') fputs("\\\\", stdout);
        else if (c < 0x20 || c >= 0x7f) printf("\\x%02x", c);
        else putchar(c);
    }
}

/* Send one record through feed_aero_message and print what arrived. */
static int emit(const char *name, const aero_message_t *m) {
    static char buf[70000];
    printf("== %s\n", name);
    feed_aero_message(m);
    int n = recv_one(json_sock, buf, sizeof(buf));
    print_json_datagram(buf, n, (int)sizeof(buf));
    int len = n;
    n = recv_one(jaero_sock, buf, sizeof(buf));
    printf("JAERO ");
    if (n < 0) printf("(none)");
    else if (n > (int)sizeof(buf) - 1) printf("(invalid: oversized datagram)");
    else print_escaped(buf, n);
    putchar('\n');
    fflush(stdout);
    return len;
}

static void base_msg(aero_message_t *m) {
    memset(m, 0, sizeof(*m));
    m->channel_id = 3;
    m->aes_id = 0xA1B2C3;
    m->ges_id = 0x90;
    m->qno = 0x0F;
    m->refno = 0x2A;
    m->downlink = 0;
    m->lat = NAN;
    m->lon = NAN;
    m->alt_ft = -1;
    m->mode = '2';
    m->ack = '!';
    m->block_id = 'A';
    strcpy(m->reg, ".N123AB");
    strcpy(m->label, "H1");
}

static void set_text(aero_message_t *m, const char *t) {
    size_t n = strlen(t);
    if (n > sizeof(m->text) - 1) n = sizeof(m->text) - 1;
    memcpy(m->text, t, n);
    m->text[n] = '\0';
    m->text_len = (int)n;
}

static void set_meta(aero_message_t *m, const char *sub, const char *mfi) {
#ifdef HAVE_META
    aero_message_set_acars_meta(m, sub, mfi, 0);
#else
    (void)m; (void)sub; (void)mfi;
#endif
}

/* Same population as jaero_acars_data_cb() in main.c. */
static void populate(aero_message_t *out, la_acars_msg *amsg, const fx_acars_t *fx) {
    memset(out, 0, sizeof(*out));
    out->channel_id = 3;
    out->aes_id = 0xA1B2C3;
    out->ges_id = 0x90;
    out->qno = 0x0F;
    out->refno = 0x2A;
    out->downlink = fx->downlink;
    out->lat = NAN;
    out->lon = NAN;
    out->alt_ft = -1;
    out->has_position = 0;
    out->mode = amsg->mode;
    out->block_id = amsg->block_id;
    out->ack = amsg->ack;
    strncpy(out->reg, amsg->reg, sizeof(out->reg) - 1);
    strncpy(out->flight, amsg->flight_id, sizeof(out->flight) - 1);
    strncpy(out->label, amsg->label, sizeof(out->label) - 1);
#ifdef HAVE_META
    aero_message_set_acars_meta(out, amsg->sublabel, amsg->mfi,
        amsg->reasm_status == LA_REASM_COMPLETE);
#endif
    if (amsg->txt) {
        int tl = (int)strlen(amsg->txt);
        if (tl > (int)sizeof(out->text) - 1)
            tl = sizeof(out->text) - 1;
        memcpy(out->text, amsg->txt, tl);
        out->text_len = tl;
    }
}

/* Position extraction in the same order as jaero_acars_data_cb(), with the
 * production helpers, on the same amsg->txt. One deliberate gap: the ADS-C
 * step (extract_adsc_position) is a static function inside main.c and is
 * not reachable from a test without refactoring main.c, so a message with
 * an ADS-C node is reported as such and its text helpers are not run
 * (main.c only falls back to them when ADS-C yields no position). The
 * ADS-C values themselves are checked in the embedded libacars tree. */
static void print_position(la_proto_node *tree, la_acars_msg *amsg) {
    if (la_proto_tree_find_adsc(tree)) {
        printf("POS adsc (extract_adsc_position is static in main.c; not executed)\n");
        return;
    }
    double lat = 0, lon = 0;
    int alt_ft = -99999;
    const char *src = "none";
    if (acars_extract_text_position(amsg->label, amsg->txt, &lat, &lon))
        src = "text";
    else if (acars_extract_waypoint_position(amsg->label, amsg->txt, &lat, &lon))
        src = "waypoint";
    if (amsg->txt) {
        int text_alt = 0;
        if (acars_extract_text_altitude(amsg->txt, &text_alt))
            alt_ft = text_alt;
    }
    if (strcmp(src, "none"))
        printf("POS %s lat=%.6f lon=%.6f alt=%d\n", src, lat, lon,
               alt_ft == -99999 ? -1 : alt_ft);
    else
        printf("POS none\n");
    if (amsg->txt && amsg->label[0] == 'H' && amsg->label[1] == '1' &&
        strncmp(amsg->txt, "FPN", 3) == 0)
        printf("FPN learned=%d\n", learned_wp_parse_fpn(amsg->txt));
}

static void run_acars_fixtures(void) {
    la_reasm_ctx *ctx = la_reasm_ctx_new();
    for (size_t i = 0; i < FX_ACARS_COUNT; i++) {
        const fx_acars_t *fx = &FX_ACARS[i];
        uint8_t frame[512];
        int n = fx_frame(frame, sizeof(frame), '2', fx->reg7, 0x15, fx->label,
                         fx->blk, fx->text, fx->final);
        struct timeval tv = { FIXED_SEC + (long)i, 0 };
        la_proto_node *tree = la_acars_parse_and_reassemble(frame, n,
            fx->downlink ? LA_MSG_DIR_AIR2GND : LA_MSG_DIR_GND2AIR, ctx, tv);
        la_proto_node *an = tree ? la_proto_tree_find_acars(tree) : NULL;
        la_acars_msg *amsg = an ? (la_acars_msg *)an->data : NULL;
        if (!amsg || !amsg->crc_ok) {
            printf("== %s\nFIXTURE-ERROR crc/parse\n", fx->name);
            la_proto_tree_destroy(tree);
            continue;
        }
        if (amsg->reasm_status == LA_REASM_IN_PROGRESS || amsg->err) {
            /* main.c emits nothing for these */
            printf("== %s\nJSON (not emitted: %s)\nJAERO (none)\n", fx->name,
                   la_reasm_status_name_get(amsg->reasm_status));
            la_proto_tree_destroy(tree);
            continue;
        }
        aero_message_t out;
        populate(&out, amsg, fx);
        la_vstring *arinc_vs = NULL;
        if (la_proto_tree_find_protocol(tree, &la_DEF_arinc_message) ||
            la_proto_tree_find_adsc(tree) ||
            la_proto_tree_find_cpdlc(tree)) {
            arinc_vs = la_vstring_new();
            la_proto_tree_format_json(arinc_vs, tree);
            if (arinc_vs->str && arinc_vs->str[0])
                out.arinc622_json = arinc_vs->str;
        }
        emit(fx->name, &out);
        print_position(tree, amsg);
        if (arinc_vs) la_vstring_destroy(arinc_vs, true);
        la_proto_tree_destroy(tree);
    }
    la_reasm_ctx_destroy(ctx);
}

/* Record length for m (meta cleared), measured through the real path.
 * Fails the run at once if the probe record does not arrive or has an
 * implausible length: every padding computation below depends on it.
 * FEED_DRIVER_FAIL_PROBE=1 forces the failure (selftest.sh). */
static int probe_len(aero_message_t m, const char *what) {
    static char buf[70000];
    set_meta(&m, "", "");
    feed_aero_message(&m);
    int n = recv_one(json_sock, buf, sizeof(buf));
    int j = recv_one(jaero_sock, buf, sizeof(buf));
    const char *force = getenv("FEED_DRIVER_FAIL_PROBE");
    if (force && force[0] == '1') n = -1;
    if (n <= 0 || n > 8191)
        fail_setup("length probe for %s returned %d (expected 1..8191)", what, n);
    if (j <= 0)
        fail_setup("length probe for %s: legacy datagram missing", what);
    return n;
}

/* base + (target - measured), checked against [lo, hi] before any use. */
static size_t checked_pad(long base, long target, long measured, long lo, long hi,
                          const char *what) {
    long v = base + (target - measured);
    if (v < lo || v > hi)
        fail_setup("%s: padding %ld outside %ld..%ld (target %ld, probe %ld)",
                   what, v, lo, hi, target, measured);
    return (size_t)v;
}

#define TREE_PAD_MAX 20000L

static char *tree_with_pad(size_t pad) {
    if (pad > (size_t)TREE_PAD_MAX) fail_setup("tree padding %zu too large", pad);
    char *t = malloc(pad + 16);
    if (!t) fail_setup("out of memory for %zu-byte tree", pad);
    memcpy(t, "{\"pad\":\"", 8);
    memset(t + 8, 'x', pad);
    memcpy(t + 8 + pad, "\"}", 3);
    return t;
}

/* Serialization boundaries around the 8192-byte record buffer.
 * Targets are the length of the record WITHOUT the new keys (i.e. the
 * pre-change record); the same input is used for both builds. */
static void run_boundaries(void) {
    static const int tree_targets[] = { 8163, 8164, 8165, 8190, 8191, 8192, 8193, 9500 };
    aero_message_t m;
    base_msg(&m);
    set_text(&m, "BOUNDARY TREE TEXT");
    set_meta(&m, "MD", "A6");
    for (size_t i = 0; i < sizeof(tree_targets) / sizeof(tree_targets[0]); i++) {
        size_t p0 = 100;
        char *t0 = tree_with_pad(p0);
        m.arinc622_json = t0;
        char name[64];
        snprintf(name, sizeof(name), "boundary_tree_%d", tree_targets[i]);
        int l0 = probe_len(m, name);
        free(t0);
        char *t = tree_with_pad(checked_pad((long)p0, tree_targets[i], l0,
                                            0, TREE_PAD_MAX, name));
        m.arinc622_json = t;
        emit(name, &m);
        free(t);
    }

    /* No tree: grow the record with a long station id and a long text. */
    static const int notree_targets[] = { 8163, 8164, 8165, 8190, 8191, 8192, 8193 };
    char *saved_station = station_id;
    static char station[8192];
    char text[4096];
    memset(text, 'T', 4000);
    text[4000] = '\0';
    for (size_t i = 0; i < sizeof(notree_targets) / sizeof(notree_targets[0]); i++) {
        base_msg(&m);
        set_text(&m, text);
        set_meta(&m, "MD", "A6");
        memset(station, 'S', 10); station[10] = '\0';
        station_id = station;
        char name[64];
        snprintf(name, sizeof(name), "boundary_notree_%d", notree_targets[i]);
        int l0 = probe_len(m, name);
        size_t sl = checked_pad(10, notree_targets[i], l0, 0,
                                (long)sizeof(station) - 1, name);
        memset(station, 'S', sl); station[sl] = '\0';
        emit(name, &m);
    }

    /* Tree too big AND the no-tree record too big for the metadata:
     * both optional parts go, the reception is still sent. */
    base_msg(&m);
    set_text(&m, text);
    set_meta(&m, "MD", "A6");
    memset(station, 'S', 10); station[10] = '\0';
    station_id = station;
    int l0 = probe_len(m, "boundary_both_dropped");
    size_t sl = checked_pad(10, 8170, l0, 0, (long)sizeof(station) - 1,
                            "boundary_both_dropped");
    memset(station, 'S', sl); station[sl] = '\0';
    char *big = tree_with_pad(9000);
    m.arinc622_json = big;
    emit("boundary_both_dropped", &m);
    free(big);
    station_id = saved_station;
}

/* Escaping boundaries that exist before this change (msg_text must be
 * byte-identical) plus JSON-significant metadata. */
static void run_escaping(void) {
    aero_message_t m;
    char text[4096];

    base_msg(&m);
    memset(text, '"', 4095); text[4095] = '\0';
    set_text(&m, text);
    set_meta(&m, "MD", "A6");
    emit("esc_4095_quotes", &m);

    base_msg(&m);
    text[0] = '\0';
    for (int i = 0; i < 1000; i++) strcat(text, "AB\r\n");
    set_text(&m, text);
    set_meta(&m, "MD", NULL);
    emit("esc_crlf_heavy", &m);

    base_msg(&m);
    set_text(&m, "A\x01" "B\x7f" "C");
    emit("esc_ctrl_in_text", &m);

    base_msg(&m);
    set_text(&m, "X");
    set_meta(&m, "\x01\x1f", "\"\\");
    emit("esc_ctrl_in_meta", &m);

    base_msg(&m);
    set_text(&m, "X");
    set_meta(&m, "\x80" "A", "B6");
    emit("esc_non_ascii_meta", &m);

    base_msg(&m);
    set_text(&m, "X");
    set_meta(&m, NULL, "B6");
    emit("mfi_without_sublabel", &m);

    base_msg(&m);
    set_text(&m, "");
    strcpy(m.label, "_d");
    emit("empty_ack", &m);
}

int main(void) {
    /* Both come from the shared object actually loaded at run time:
     * LA_VERSION is a data symbol exported by libacars (version.h declares
     * it extern), and dladdr() names the file that provides the parser. */
    Dl_info di;
    fprintf(stderr, "# libacars runtime LA_VERSION %s\n", LA_VERSION);
    if (dladdr((void *)la_acars_parse_and_reassemble, &di) && di.dli_fname)
        fprintf(stderr, "# libacars loaded from %s\n", di.dli_fname);
    json_sock = bind_loopback(&udp_ports[0]);
    jaero_sock = bind_loopback(&jaero_format_port);
    feed_init();
    run_acars_fixtures();
    run_escaping();
    run_boundaries();
    feed_shutdown();
    close(json_sock);
    close(jaero_sock);
    return 0;
}
