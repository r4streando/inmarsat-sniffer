/*
 * ACARS reassembly setup for Inmarsat Aero (SATCOM) reception.
 */
#ifndef ACARS_REASM_H
#define ACARS_REASM_H

#ifdef HAVE_LIBACARS
#include <stdio.h>
#include <libacars/reassembly.h>

/* Select the libacars SATCOM reassembly timeout profile and create the
 * reassembly context. Call once at startup, before any decoder thread can
 * run the ACARS callback: the libacars configuration is process-global and
 * not thread-safe.
 *
 * libacars defaults to the VHF profile (uplink 90 s, downlink 660 s); the
 * SATCOM profile is uplink 280 s, downlink 1260 s (libacars 2.2.3
 * acars.c timeout_profiles). la_config_set_int() reports success for any
 * name, so the setting is read back before it is reported.
 *
 * Prints one startup line to diag. Returns the context, or NULL if it could
 * not be created (reassembly then stays disabled, as before). *satcom is
 * set to 1 only when the read-back confirms the SATCOM bearer. */
la_reasm_ctx *acars_reasm_init(FILE *diag, int *satcom);
#endif

#endif
