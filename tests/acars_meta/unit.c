/*
 * Unit checks for aero_message_set_acars_meta() and
 * feed_format_aero_json(): metadata rules, strict escaping and the
 * documented fallback priority at the exact buffer boundaries.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "feed.h"

/* Globals feed.c expects from main.c / options.c (unused here) */
int feed_enabled = 0, jaero_format_enabled = 0, jaero_format_port = 0, udp_count = 0;
char *jaero_format_host = NULL, *satellite_name = NULL, *station_id = NULL;
char *udp_hosts[4];
int udp_ports[4];

static int failures = 0, checks = 0;
#define CHECK(cond, ...) do { checks++; if (!(cond)) { failures++; \
    printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); putchar('\n'); } } while (0)

static void base(aero_message_t *m) {
    memset(m, 0, sizeof(*m));
    m->mode = '2'; m->ack = '!'; m->block_id = 'A';
    strcpy(m->reg, ".N123AB"); strcpy(m->label, "H1");
    m->aes_id = 0xA1B2C3; m->ges_id = 0x90;
    strcpy(m->text, "X"); m->text_len = 1;
}

static int fmt(const aero_message_t *m, const char *st, size_t cap, char *buf,
               unsigned *om) {
    int first;
    return feed_format_aero_json(m, st, 1, 2, buf, cap, om, &first);
}

static void test_helper(void) {
    aero_message_t m;
    base(&m);
    aero_message_set_acars_meta(&m, "MD", "A6", 0);
    CHECK(!strcmp(m.sublabel, "MD") && !strcmp(m.mfi, "A6"), "plain copy");
    aero_message_set_acars_meta(&m, "MD", "A6", 1);
    CHECK(!m.sublabel[0] && !m.mfi[0], "LA_REASM_COMPLETE clears both");
    aero_message_set_acars_meta(&m, "", "A6", 0);
    CHECK(!m.sublabel[0] && !m.mfi[0], "MFI without sublabel is dropped");
    aero_message_set_acars_meta(&m, NULL, NULL, 0);
    CHECK(!m.sublabel[0] && !m.mfi[0], "NULL inputs");
    /* Contract: exactly two characters (libacars char[3]); anything else
     * is malformed and treated as absent, never shortened. */
    aero_message_set_acars_meta(&m, "ABC", "GH", 0);
    CHECK(!m.sublabel[0] && !m.mfi[0], "3-char sublabel rejected, not truncated");
    aero_message_set_acars_meta(&m, "A", "GH", 0);
    CHECK(!m.sublabel[0] && !m.mfi[0], "1-char sublabel rejected");
    aero_message_set_acars_meta(&m, "MD", "GHI", 0);
    CHECK(!strcmp(m.sublabel, "MD") && !m.mfi[0], "3-char MFI rejected, sublabel kept");
    aero_message_set_acars_meta(&m, "MD", "G", 0);
    CHECK(!strcmp(m.sublabel, "MD") && !m.mfi[0], "1-char MFI rejected, sublabel kept");
    aero_message_set_acars_meta(&m, "M1", "", 0);
    CHECK(!strcmp(m.sublabel, "M1") && !m.mfi[0], "sublabel only");
}

static void test_escaping(void) {
    aero_message_t m;
    char buf[8192];
    unsigned om;
    base(&m);
    aero_message_set_acars_meta(&m, "\"\\", "\x01\x1f", 0);
    int n = fmt(&m, NULL, sizeof(buf), buf, &om);
    CHECK(n > 0 && strstr(buf, ",\"sublabel\":\"\\\"\\\\\"") != NULL, "quote/backslash: %s", buf);
    CHECK(strstr(buf, ",\"mfi\":\"\\u0001\\u001f\"") != NULL, "control chars as \\u00XX: %s", buf);
    CHECK(om == 0, "nothing omitted (om=%u)", om);

    base(&m);
    strcpy(m.sublabel, "\x80" "A");
    strcpy(m.mfi, "B6");
    n = fmt(&m, NULL, sizeof(buf), buf, &om);
    CHECK(n > 0 && !strstr(buf, "sublabel") && !strstr(buf, "\"mfi\""),
          "non-ASCII sublabel omitted with its MFI: %s", buf);
    CHECK(om == FEED_AERO_OMIT_META_INVALID, "flagged invalid (om=%u)", om);

    base(&m);
    strcpy(m.sublabel, "M1");
    strcpy(m.mfi, "\xff" "Z");
    n = fmt(&m, NULL, sizeof(buf), buf, &om);
    CHECK(n > 0 && strstr(buf, ",\"sublabel\":\"M1\"") && !strstr(buf, "\"mfi\""),
          "invalid MFI dropped, sublabel kept: %s", buf);
    CHECK(om == FEED_AERO_OMIT_META_INVALID, "flagged invalid (om=%u)", om);

    base(&m);
    n = fmt(&m, NULL, sizeof(buf), buf, &om);
    CHECK(n > 0 && !strstr(buf, "sublabel") && !strstr(buf, "\"mfi\"") && om == 0,
          "absent metadata emits no keys: %s", buf);
}

/* Length of the record for a given variant (big buffer). */
static int len_of(const aero_message_t *m, const char *st, int tree, int meta) {
    static char big[70000];
    aero_message_t c = *m;
    if (!tree) c.arinc622_json = NULL;
    if (!meta) { c.sublabel[0] = '\0'; c.mfi[0] = '\0'; }
    unsigned om;
    return fmt(&c, st, sizeof(big), big, &om);
}

static char *pad_tree(size_t pad) {
    char *t = malloc(pad + 16);
    memcpy(t, "{\"pad\":\"", 8);
    memset(t + 8, 'x', pad);
    memcpy(t + 8 + pad, "\"}", 3);
    return t;
}

/* Fallback priority at cap = 8192 (feed_aero_message's buffer):
 * a record of length L is sent iff L <= 8191. */
static void test_boundaries(void) {
    const size_t cap = 8192;
    static char buf[8192];
    aero_message_t m;
    unsigned om;

    base(&m);
    aero_message_set_acars_meta(&m, "MD", "A6", 0);
    char *t = pad_tree(100);
    m.arinc622_json = t;
    int meta_len = len_of(&m, NULL, 1, 1) - len_of(&m, NULL, 1, 0);
    CHECK(meta_len == 27, "meta adds 27 bytes (got %d)", meta_len);
    int base_tree = len_of(&m, NULL, 1, 0);
    free(t);

    /* T = length of the tree record without the new keys */
    static const struct { int T; int want_tree, want_meta; unsigned want_om; } tc[] = {
        { 8164, 1, 1, 0 },                               /* full = 8191 */
        { 8165, 1, 0, FEED_AERO_OMIT_META_SIZE },        /* full = 8192 */
        { 8166, 1, 0, FEED_AERO_OMIT_META_SIZE },        /* full = 8193 */
        { 8191, 1, 0, FEED_AERO_OMIT_META_SIZE },        /* tree-only fits exactly */
        { 8192, 0, 1, FEED_AERO_OMIT_TREE },             /* pre-existing fallback */
        { 8193, 0, 1, FEED_AERO_OMIT_TREE },
    };
    for (size_t i = 0; i < sizeof(tc) / sizeof(tc[0]); i++) {
        t = pad_tree(100 + (size_t)(tc[i].T - base_tree));
        m.arinc622_json = t;
        CHECK(len_of(&m, NULL, 1, 0) == tc[i].T, "setup T=%d", tc[i].T);
        int n = fmt(&m, NULL, cap, buf, &om);
        int has_tree = n > 0 && strstr(buf, "\"arinc622\"") != NULL;
        int has_meta = n > 0 && strstr(buf, "\"sublabel\":\"MD\"") != NULL
                             && strstr(buf, "\"mfi\":\"A6\"") != NULL;
        CHECK(n > 0 && (size_t)n < cap, "T=%d sent (n=%d)", tc[i].T, n);
        CHECK(has_tree == tc[i].want_tree, "T=%d tree=%d want %d", tc[i].T, has_tree, tc[i].want_tree);
        CHECK(has_meta == tc[i].want_meta, "T=%d meta=%d want %d", tc[i].T, has_meta, tc[i].want_meta);
        CHECK(om == tc[i].want_om, "T=%d omitted=%u want %u", tc[i].T, om, tc[i].want_om);
        CHECK(n == (tc[i].want_tree ? tc[i].T : len_of(&m, NULL, 0, 0))
                   + (tc[i].want_meta ? meta_len : 0), "T=%d length %d", tc[i].T, n);
        free(t);
    }

    /* No tree; record grown with the station id. U = record without keys. */
    static char st[9000];
    base(&m);
    aero_message_set_acars_meta(&m, "MD", "A6", 0);
    memset(st, 'S', 10); st[10] = '\0';
    int base_nt = len_of(&m, st, 0, 0);
    static const struct { int U; int sent, want_meta; unsigned want_om; } nc[] = {
        { 8164, 1, 1, 0 },
        { 8165, 1, 0, FEED_AERO_OMIT_META_SIZE },
        { 8191, 1, 0, FEED_AERO_OMIT_META_SIZE },
        { 8192, 0, 0, FEED_AERO_OMIT_META_SIZE },   /* dropped before too */
    };
    for (size_t i = 0; i < sizeof(nc) / sizeof(nc[0]); i++) {
        size_t sl = 10 + (size_t)(nc[i].U - base_nt);
        memset(st, 'S', sl); st[sl] = '\0';
        CHECK(len_of(&m, st, 0, 0) == nc[i].U, "setup U=%d", nc[i].U);
        int n = fmt(&m, st, cap, buf, &om);
        CHECK((n > 0) == nc[i].sent, "U=%d sent=%d", nc[i].U, n > 0);
        if (n > 0)
            CHECK((strstr(buf, "\"sublabel\"") != NULL) == nc[i].want_meta, "U=%d meta", nc[i].U);
        CHECK(om == nc[i].want_om, "U=%d omitted=%u want %u", nc[i].U, om, nc[i].want_om);
    }

    /* Both optional parts too big: both go, the reception is still sent. */
    {
        size_t sl = 10 + (size_t)(8170 - base_nt);
        memset(st, 'S', sl); st[sl] = '\0';
        t = pad_tree(9000);
        m.arinc622_json = t;
        int n = fmt(&m, st, cap, buf, &om);
        CHECK(n == 8170, "both dropped, sent at 8170 (n=%d)", n);
        CHECK(om == (FEED_AERO_OMIT_TREE | FEED_AERO_OMIT_META_SIZE), "om=%u", om);
        free(t);
    }
}

int main(void) {
    test_helper();
    test_escaping();
    test_boundaries();
    printf("unit: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
