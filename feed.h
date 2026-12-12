/*
 * JSON feed output and UDP forwarding
 *
 * Copyright (c) 2026 CEMAXECUTER LLC
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef FEED_H
#define FEED_H

#include "stdc_decode.h"
#include "aero_decode.h"

/* Initialize the feed subsystem (opens UDP sockets, etc).
 * Call after parse_options(). */
void feed_init(void);

/* Send a decoded STD-C message as JSON.
 * Writes to stdout if --feed is enabled.
 * Sends via UDP if --udp endpoints are configured. */
void feed_stdc_message(const stdc_message_t *msg);

/* Send a decoded Aero/ACARS message as JSON.
 * Output format is compatible with JAERO's JSON feed. */
void feed_aero_message(const aero_message_t *msg);

/* What feed_format_aero_json() had to leave out of a record. */
#define FEED_AERO_OMIT_TREE         0x1u  /* embedded libacars tree (size) */
#define FEED_AERO_OMIT_META_SIZE    0x2u  /* sublabel/mfi (size) */
#define FEED_AERO_OMIT_META_INVALID 0x4u  /* sublabel/mfi not representable */

/* Format one JAERO JSONdump record into buf (no I/O, no clock), as sent by
 * feed_aero_message(). Returns the record length, or -1 if no variant
 * fits in cap. See feed.c for the fallback priority. omitted and
 * first_len (length of the full record) may be NULL. */
int feed_format_aero_json(const aero_message_t *msg, const char *station,
                          long sec, long usec, char *buf, size_t cap,
                          unsigned *omitted, int *first_len);

/* Shut down the feed subsystem. */
void feed_shutdown(void);

/* Number of JSON lines dropped because the stdout writer queue was full
 * (downstream pipe consumer is stalled). Exposed for the status line and
 * web dashboard so operators can tell decode is healthy but the feed
 * sink is falling behind. */
unsigned long feed_get_json_drops(void);

#endif
