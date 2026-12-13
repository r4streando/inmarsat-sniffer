/* Stand-in for inmarsat-sniffer in selftest.sh: runs the production
 * acars_reasm_init() (so the startup line and the LD_PRELOAD control behave
 * as in the binary), then fails in the way FAKE_MODE says. Test
 * infrastructure only. */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "acars_reasm.h"
int main(void) {
    const char *mode = getenv("FAKE_MODE");
    int satcom = 0;
    la_reasm_ctx *ctx = acars_reasm_init(stderr, &satcom);
    if (mode && !strcmp(mode, "crash")) raise(SIGSEGV);
    if (mode && !strcmp(mode, "hang")) for (;;) pause();
    if (mode && !strcmp(mode, "termhang")) {         /* ignores SIGTERM */
        signal(SIGTERM, SIG_IGN);
        for (;;) pause();
    }
    if (mode && !strcmp(mode, "exit1")) return 1;
    if (mode && !strcmp(mode, "fallback_early0") && !satcom)
        return 0;                                    /* warning, then early exit 0 */
    if (mode && !strcmp(mode, "dup")) {              /* diagnostic printed twice */
        la_reasm_ctx *again = acars_reasm_init(stderr, NULL);
        if (again) la_reasm_ctx_destroy(again);
    }
    if (mode && !strcmp(mode, "contradict"))         /* success, then a fallback warning */
        fprintf(stderr, "libacars 2.2.3: ACARS reassembly active, WARNING: SATCOM "
                "timers not selected (acars_bearer=1)\n");
    fprintf(stderr, "\nShutting down...\n");
    if (ctx) la_reasm_ctx_destroy(ctx);
    return 0;
}
