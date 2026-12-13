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
    la_reasm_ctx *ctx = acars_reasm_init(stderr, NULL);
    if (mode && !strcmp(mode, "crash")) raise(SIGSEGV);
    if (mode && !strcmp(mode, "hang")) for (;;) pause();
    if (mode && !strcmp(mode, "exit1")) return 1;
    fprintf(stderr, "\nShutting down...\n");
    if (ctx) la_reasm_ctx_destroy(ctx);
    return 0;
}
