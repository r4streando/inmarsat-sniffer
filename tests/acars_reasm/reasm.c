/*
 * Offline check of the ACARS reassembly timeout profile (issue #5, M4).
 *
 * usage: reasm satcom   -- context from the production acars_reasm_init()
 *        reasm default  -- libacars defaults (VHF), as before this change
 *
 * Feeds synthetic two-block ACARS messages to la_acars_parse_and_reassemble()
 * with explicit rx timestamps (no wall clock, no sleeps) and prints one line
 * per case: "<case> <status of each block> <text of the last block>". run.sh
 * compares the output with the expected table. Three-block cases check, in
 * one context, that the limit counts from the first block.
 *
 * libacars 2.2.3 semantics (reassembly.c la_reasm_timed_out): a fragment is
 * late only if rx > first_fragment_rx + timeout (strictly), measured from the
 * FIRST fragment. A late downlink continuation finds no entry and is
 * "out of sequence"; a late final uplink block starts over and is "skipped".
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <libacars/libacars.h>
#include <libacars/acars.h>
#include <libacars/reassembly.h>
#include <libacars/version.h>
#include "acars_reasm.h"

static int mode_satcom;

static uint16_t crc16(const uint8_t *p, size_t n) {   /* libacars la_crc16_ccitt */
    uint16_t crc = 0;
    while (n--) {
        crc ^= *p++;
        for (int i = 0; i < 8; i++)
            crc = (crc & 1) ? (uint16_t)((crc >> 1) ^ 0x8408) : (uint16_t)(crc >> 1);
    }
    return crc;
}

/* Bytes after SOH, as main.c passes them: mode reg[7] ack label[2] blk STX
 * text ETX|ETB crc[2] DEL. */
static size_t frame(uint8_t *out, const char *reg, char blk, const char *text, int final) {
    size_t n = 0;
    out[n++] = '2';
    memcpy(out + n, reg, 7); n += 7;
    out[n++] = 0x15;                       /* NAK */
    out[n++] = 'H'; out[n++] = '1';
    out[n++] = (uint8_t)blk;
    out[n++] = 0x02;                       /* STX */
    memcpy(out + n, text, strlen(text)); n += strlen(text);
    out[n++] = final ? 0x03 : 0x17;        /* ETX : ETB */
    uint16_t crc = crc16(out, n);
    out[n++] = crc & 0xff;
    out[n++] = crc >> 8;
    out[n++] = 0x7f;                       /* DEL */
    return n;
}

static la_reasm_ctx *new_ctx(void) {
    if (!mode_satcom) return la_reasm_ctx_new();
    static FILE *null;
    if (!null) null = fopen("/dev/null", "w");
    int satcom = 0;
    la_reasm_ctx *ctx = acars_reasm_init(null, &satcom);
    if (!ctx || !satcom) { fprintf(stderr, "acars_reasm_init failed\n"); exit(1); }
    return ctx;
}

static const char *feed(la_reasm_ctx *ctx, int down, const uint8_t *buf, size_t n,
                        struct timeval tv, char *text, size_t text_size) {
    la_proto_node *tree = la_acars_parse_and_reassemble(buf, (int)n,
        down ? LA_MSG_DIR_AIR2GND : LA_MSG_DIR_GND2AIR, ctx, tv);
    la_acars_msg *m = tree ? (la_acars_msg *)la_proto_tree_find_acars(tree)->data : NULL;
    if (!m || m->err || !m->crc_ok) { fprintf(stderr, "bad frame\n"); exit(1); }
    const char *status = la_reasm_status_name_get(m->reasm_status);
    snprintf(text, text_size, "%s", m->txt ? m->txt : "");
    la_proto_tree_destroy(tree);
    return status;
}

/* Two-block message; the second block arrives `late_s` s + `late_us` us
 * after the first. Prints the first and second block statuses. */
static void two_blocks(const char *name, int down, long late_s, long late_us) {
    static int serial;
    char reg[16], t1[32], t2[32], text[64];
    uint8_t buf[128];
    size_t n;
    snprintf(reg, sizeof reg, ".N%05d", ++serial);   /* own reassembly key (7 chars) */
    la_reasm_ctx *ctx = new_ctx();
    struct timeval tv0 = { .tv_sec = 1800000000, .tv_usec = 0 };
    struct timeval tv1 = { .tv_sec = tv0.tv_sec + late_s, .tv_usec = late_us };
    const char *s1, *s2;
    if (down) {                            /* msgno M01, sequence A then B */
        snprintf(t1, sizeof t1, "M01AXX0001PART1-");
        snprintf(t2, sizeof t2, "M01BXX0001PART2");
        n = frame(buf, reg, '1', t1, 0); s1 = feed(ctx, 1, buf, n, tv0, text, sizeof text);
        n = frame(buf, reg, '2', t2, 1); s2 = feed(ctx, 1, buf, n, tv1, text, sizeof text);
    } else {                               /* block IDs A then B */
        n = frame(buf, reg, 'A', "PART1-", 0); s1 = feed(ctx, 0, buf, n, tv0, text, sizeof text);
        n = frame(buf, reg, 'B', "PART2", 1);  s2 = feed(ctx, 0, buf, n, tv1, text, sizeof text);
    }
    printf("%-28s %-12s %-16s %s\n", name, s1, s2, text);
    la_reasm_ctx_destroy(ctx);
}

/* Three blocks in one context: the limit counts from the FIRST block, so the
 * final block can be late although it follows the middle one closely. */
static void three_blocks(const char *name, int down, long mid_s, long last_s, long last_us) {
    static int serial;
    char reg[16], text[64];
    uint8_t buf[128];
    size_t n;
    snprintf(reg, sizeof reg, ".T%05d", ++serial);
    la_reasm_ctx *ctx = new_ctx();
    struct timeval tv0 = { .tv_sec = 1800000000, .tv_usec = 0 };
    struct timeval tv1 = { .tv_sec = tv0.tv_sec + mid_s, .tv_usec = 0 };
    struct timeval tv2 = { .tv_sec = tv0.tv_sec + last_s, .tv_usec = last_us };
    const char *s1, *s2, *s3;
    if (down) {
        n = frame(buf, reg, '1', "M03AXX0001P1-", 0); s1 = feed(ctx, 1, buf, n, tv0, text, sizeof text);
        n = frame(buf, reg, '2', "M03BXX0001P2-", 0); s2 = feed(ctx, 1, buf, n, tv1, text, sizeof text);
        n = frame(buf, reg, '3', "M03CXX0001P3", 1);  s3 = feed(ctx, 1, buf, n, tv2, text, sizeof text);
    } else {
        n = frame(buf, reg, 'A', "P1-", 0); s1 = feed(ctx, 0, buf, n, tv0, text, sizeof text);
        n = frame(buf, reg, 'B', "P2-", 0); s2 = feed(ctx, 0, buf, n, tv1, text, sizeof text);
        n = frame(buf, reg, 'C', "P3", 1);  s3 = feed(ctx, 0, buf, n, tv2, text, sizeof text);
    }
    printf("%-28s %-12s %-16s %-16s %s\n", name, s1, s2, s3, text);
    la_reasm_ctx_destroy(ctx);
}

static void single_block(const char *name, int down) {
    uint8_t buf[128];
    char text[64];
    la_reasm_ctx *ctx = new_ctx();
    struct timeval tv0 = { .tv_sec = 1800000000, .tv_usec = 0 };
    size_t n = down ? frame(buf, ".N99999", '1', "M02AXX0001ONEBLOCK", 1)
                    : frame(buf, ".N99998", 'A', "ONEBLOCK", 1);
    const char *s = feed(ctx, down, buf, n, tv0, text, sizeof text);
    printf("%-28s %-12s %-16s %s\n", name, "-", s, text);
    la_reasm_ctx_destroy(ctx);
}

int main(int argc, char **argv) {
    if (argc != 2 || (strcmp(argv[1], "satcom") && strcmp(argv[1], "default"))) {
        fprintf(stderr, "usage: %s satcom|default\n", argv[0]);
        return 2;
    }
    mode_satcom = !strcmp(argv[1], "satcom");
    long bearer = -1;
    if (mode_satcom) la_reasm_ctx_destroy(new_ctx());
    la_config_get_int("acars_bearer", &bearer);
    printf("acars_bearer %ld\n", bearer);
    /* From the shared object actually loaded (run.sh compares the file). */
    Dl_info di;
    fprintf(stderr, "libacars %s\n", LA_VERSION);
    if (dladdr((void *)la_acars_parse_and_reassemble, &di) && di.dli_fname)
        fprintf(stderr, "libacars loaded from %s\n", di.dli_fname);

    single_block("down-single", 1);
    single_block("up-single", 0);
    two_blocks("down-0s", 1, 0, 0);
    two_blocks("down-660s", 1, 660, 0);        /* VHF downlink limit */
    two_blocks("down-660s+1us", 1, 660, 1);
    two_blocks("down-900s", 1, 900, 0);
    two_blocks("down-1260s", 1, 1260, 0);      /* SATCOM downlink limit */
    two_blocks("down-1260s+1us", 1, 1260, 1);
    two_blocks("down-1500s", 1, 1500, 0);
    two_blocks("up-0s", 0, 0, 0);
    two_blocks("up-90s", 0, 90, 0);            /* VHF uplink limit */
    two_blocks("up-90s+1us", 0, 90, 1);
    two_blocks("up-200s", 0, 200, 0);
    two_blocks("up-280s", 0, 280, 0);          /* SATCOM uplink limit */
    two_blocks("up-280s+1us", 0, 280, 1);
    two_blocks("up-600s", 0, 600, 0);
    three_blocks("down3-1000s-1260s", 1, 1000, 1260, 0);
    three_blocks("down3-1000s-1260s+1us", 1, 1000, 1260, 1);
    three_blocks("up3-200s-280s", 0, 200, 280, 0);
    three_blocks("up3-200s-280s+1us", 0, 200, 280, 1);
    return 0;
}
