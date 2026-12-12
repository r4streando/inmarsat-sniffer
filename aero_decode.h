/*
 * Aero ACARS decoded-message struct
 *
 * Copyright (c) 2026 CEMAXECUTER LLC
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef AERO_DECODE_H
#define AERO_DECODE_H

#include <stdint.h>
#include <string.h>

typedef struct {
    char reg[16];
    char flight[16];
    char label[4];
    /* H1 sublabel and MFI as extracted by libacars, or "" when not
     * available. Sized like la_acars_msg: two characters plus NUL. */
    char sublabel[3];
    char mfi[3];
    char mode;
    char block_id;
    char ack;
    double lat, lon;
    int alt_ft;
    int has_position;
    char text[4096];
    int text_len;
    int channel_id;
    uint64_t timestamp;
    uint32_t aes_id;
    uint8_t ges_id;
    uint8_t qno;
    uint8_t refno;
    int downlink;              /* 1 = aircraft->ground, 0 = ground->aircraft */
    const char *arinc622_json; /* libacars proto-tree JSON, or NULL */
    const uint8_t *raw_data;
    int raw_len;
} aero_message_t;

/* Record the H1 sublabel / MFI that libacars extracted from this message.
 *
 * libacars extracts them per ACARS block, before reassembly. For a completed
 * multiblock reassembly (reasm_complete != 0) the values belong to the final
 * block only: normally empty, occasionally a spurious match on prefix-like
 * text. They do not describe the assembled message, so they are not kept.
 * Every other emitted status carries the block's own text, so the values
 * describe exactly the text that is emitted as msg_text.
 *
 * The MFI is kept only together with a sublabel (libacars looks for it only
 * after a sublabel). Nothing is synthesized: absent stays "". */
static inline void aero_message_set_acars_meta(aero_message_t *m,
                                               const char *sublabel,
                                               const char *mfi,
                                               int reasm_complete) {
    m->sublabel[0] = '\0';
    m->mfi[0] = '\0';
    if (reasm_complete || !sublabel || !sublabel[0]) return;
    size_t n = strnlen(sublabel, sizeof(m->sublabel) - 1);
    memcpy(m->sublabel, sublabel, n);
    m->sublabel[n] = '\0';
    if (mfi && mfi[0]) {
        n = strnlen(mfi, sizeof(m->mfi) - 1);
        memcpy(m->mfi, mfi, n);
        m->mfi[n] = '\0';
    }
}

#endif
