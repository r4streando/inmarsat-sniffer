/*
 * Synthetic ACARS fixtures for the sublabel/MFI regression tests.
 *
 * Every frame is built in the test (mode, reg, ack, label, block ID, STX,
 * text, ETX/ETB) with a valid CRC, so no RF capture is needed. Nothing
 * here is a real reception.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ACARS_META_FIXTURES_H
#define ACARS_META_FIXTURES_H

#include <stdint.h>
#include <string.h>

/* CRC-16/CCITT as libacars computes it (reflected, poly 0x8408, init 0,
 * stored little-endian). The tests assert crc_ok on every frame. */
static inline uint16_t fx_crc16(const uint8_t *d, size_t n) {
    uint16_t crc = 0;
    while (n--) {
        crc ^= *d++;
        for (int i = 0; i < 8; i++)
            crc = (crc & 1) ? (uint16_t)((crc >> 1) ^ 0x8408) : (uint16_t)(crc >> 1);
    }
    return crc;
}

/* Build the bytes libacars expects (after SOH, up to and including DEL).
 * Returns the frame length. */
static inline int fx_frame(uint8_t *b, size_t cap, char mode, const char *reg7,
                           uint8_t ack, const char *label, char blk,
                           const char *text, int final) {
    size_t tl = strlen(text), n = 0;
    if (cap < tl + 17) return -1;
    b[n++] = (uint8_t)mode;
    memcpy(b + n, reg7, 7); n += 7;
    b[n++] = ack;
    b[n++] = (uint8_t)label[0];
    b[n++] = (uint8_t)label[1];
    b[n++] = (uint8_t)blk;
    b[n++] = 0x02;                       /* STX */
    memcpy(b + n, text, tl); n += tl;
    b[n++] = final ? 0x03 : 0x17;        /* ETX / ETB */
    uint16_t c = fx_crc16(b, n);
    b[n++] = (uint8_t)(c & 0xff);
    b[n++] = (uint8_t)(c >> 8);
    b[n++] = 0x7f;                       /* DEL */
    return (int)n;
}

typedef struct {
    const char *name;
    int downlink;        /* direction flag as the sniffer passes it */
    const char *reg7;
    const char *label;
    char blk;
    const char *text;    /* downlinks include msg number (4) + flight (6) */
    int final;           /* 0 = ETB (more blocks follow) */
} fx_acars_t;

/* Fed in order through one shared reassembly context. */
static const fx_acars_t FX_ACARS[] = {
    /* 1  ordinary H1 uplink with a sublabel */
    {"ul_sublabel",          0, ".N123AB", "H1", 'A', "- #MDHELLO WORLD", 1},
    /* 2  H1 uplink with sublabel and MFI */
    {"ul_sublabel_mfi",      0, ".N123AB", "H1", 'B', "- #MD/A6 FREE TEXT", 1},
    /* 3  H1 downlinks with direction-specific prefixes */
    {"dl_sublabel",          1, ".N123AB", "H1", '1', "M01AAB1234#M1BPOS N1810", 1},
    {"dl_sublabel_mfi",      1, ".N123AB", "H1", '2', "M02AAB1234#M1B/B6 REQ", 1},
    /* 4  ARINC-622 application (CPDLC connect request header): libacars
     *    builds a tree, so arinc622 is emitted alongside the new keys */
    {"ul_arinc622_cpdlc",    0, ".N123AB", "H1", 'C', "- #MD/AA ATLXXCA.CR1.N123AB0FC8", 1},
    /* 5  no sublabel / MFI */
    {"ul_no_prefix",         0, ".N123AB", "H1", 'D', "PLAIN UPLINK", 1},
    {"ul_non_h1_prefix",     0, ".N123AB", "80", 'E', "- #MD/A6 X", 1},
    {"dl_non_h1_prefix",     1, ".N123AB", "5U", '3', "M03AAB1234#M1BXYZ", 1},
    /* 6  prefix-like text libacars must leave alone (or only partly use) */
    {"ul_prefix_too_short",  0, ".N123AB", "H1", 'F', "- #M", 1},
    {"ul_mfi_no_space",      0, ".N123AB", "H1", 'G', "- #MD/A6X", 1},
    {"dl_hash_without_B",    1, ".N123AB", "H1", '4', "M04AAB1234#M1XPOS", 1},
    {"dl_uplink_style",      1, ".N123AB", "H1", '5', "M05AAB1234- #MDX", 1},
    {"ul_parsed_as_downlink",1, ".N123AB", "H1", 'H', "- #MD/A6 X", 1},
    /* 7  JSON-significant characters in sublabel / MFI (no validation in
     *    libacars) */
    {"ul_quote_backslash",   0, ".N123AB", "H1", 'I', "- #\"\\/\\\" X", 1},
    /* 8  multiblock: real metadata is in the first block; the completed
     *    reassembly must NOT carry the final block's values */
    {"mb_dl_frag1",          1, ".N456CD", "H1", '6', "M10AAB5678#M1B/B6 PART ONE ", 0},
    {"mb_dl_frag2_final",    1, ".N456CD", "H1", '7', "M10BAB5678PART TWO", 1},
    {"mb_dl2_frag1",         1, ".N456CD", "H1", '8', "M11AAB5678#M1BFIRST ", 0},
    {"mb_dl2_frag2_prefixlike", 1, ".N456CD", "H1", '9', "M11BAB5678#Z9B/Q1 TAIL", 1},
    {"mb_ul_fragA",          0, ".N789EF", "H1", 'J', "- #MD/A6 UPLINK PART1 ", 0},
    {"mb_ul_fragB_final",    0, ".N789EF", "H1", 'K', "UPLINK PART2", 1},
};
#define FX_ACARS_COUNT (sizeof(FX_ACARS) / sizeof(FX_ACARS[0]))

#endif
