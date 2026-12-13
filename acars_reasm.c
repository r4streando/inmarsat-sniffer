/*
 * ACARS reassembly setup for Inmarsat Aero (SATCOM) reception.
 */
#ifdef HAVE_LIBACARS
#include "acars_reasm.h"
#include <libacars/libacars.h>
#include <libacars/acars.h>
#include <libacars/version.h>

la_reasm_ctx *acars_reasm_init(FILE *diag, int *satcom) {
    long int bearer = LA_ACARS_BEARER_INVALID;
    (void)la_config_set_int("acars_bearer", LA_ACARS_BEARER_SATCOM);
    int ok = la_config_get_int("acars_bearer", &bearer) &&
             bearer == LA_ACARS_BEARER_SATCOM;
    if (satcom) *satcom = ok;

    la_reasm_ctx *ctx = la_reasm_ctx_new();
    if (!ctx) return NULL;
    if (ok)
        fprintf(diag, "libacars %s: ACARS reassembly active (SATCOM timers)\n",
                LA_VERSION);
    else
        fprintf(diag, "libacars %s: ACARS reassembly active, WARNING: SATCOM "
                "timers not selected (acars_bearer=%ld)\n", LA_VERSION, bearer);
    return ctx;
}
#else
typedef int acars_reasm_unused;  /* ISO C: no empty translation unit */
#endif
