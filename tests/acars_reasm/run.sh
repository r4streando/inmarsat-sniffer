#!/bin/sh
# Offline check of the libacars SATCOM reassembly timeout profile (issue #5).
# No SDR, no RF, no network, no wall-clock sleeps.
#
# usage: tests/acars_reasm/run.sh [-l LIBACARS_PREFIX] [-p BINARY] [-n]
#   -l  libacars install prefix (include/libacars-2, lib/). The harness and
#       (with -p) the binary must then link AND load exactly
#       PREFIX/lib/libacars-2.so.2 (after resolving symlinks); any other
#       library fails the run. Default: pkg-config libacars-2.
#   -p  a built inmarsat-sniffer (with libacars): also check that its real
#       startup path reports SATCOM timers and exits cleanly at end of input,
#       and that it does not claim SATCOM when the setting is silently ignored
#       (LD_PRELOAD negative control)
#   -n  build without sanitizers (default: ASan + UBSan)
#
# RUN_TIMEOUT (seconds, default 120) bounds each run of the binary; it is
# killed RUN_KILL_AFTER seconds (default 10) later if it ignores SIGTERM.
#
# 1. reasm satcom : contexts from the production acars_reasm_init() must give
#                   the SATCOM table (uplink 280 s, downlink 1260 s).
# 2. reasm default: libacars defaults must give the VHF table (90 s / 660 s),
#                   so the two tables really differ at the tested offsets.
# Exit status 0 only if every check passes.
set -eu

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
PREFIX= BINARY=
SAN="-fsanitize=address,undefined -fno-omit-frame-pointer"
while getopts l:p:n opt; do
    case $opt in
    l) PREFIX=$OPTARG ;;
    p) BINARY=$OPTARG ;;
    n) SAN= ;;
    *) exit 2 ;;
    esac
done
die() { echo "FAIL: $*"; exit 1; }

# Requested library (same checks as tests/acars_meta/run.sh).
EXPECT_LIB=
if [ -n "$PREFIX" ]; then
    [ -f "$PREFIX/include/libacars-2/libacars/libacars.h" ] ||
        die "requested libacars headers missing under $PREFIX/include/libacars-2"
    [ -e "$PREFIX/lib/libacars-2.so.2" ] ||
        die "requested libacars missing: $PREFIX/lib/libacars-2.so.2"
    EXPECT_LIB=$(readlink -f "$PREFIX/lib/libacars-2.so.2")
    LA_CFLAGS="-I$PREFIX/include/libacars-2"
    LA_LIBS="-L$PREFIX/lib -Wl,-rpath,$PREFIX/lib -lacars-2"
else
    LA_CFLAGS=$(pkg-config --cflags libacars-2)
    LA_LIBS=$(pkg-config --libs libacars-2)
fi
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
CC=${CC:-cc}

# shellcheck disable=SC2086
$CC -std=gnu11 -g -O1 -Wall -Wextra -Werror $SAN -DHAVE_LIBACARS -I"$ROOT" $LA_CFLAGS \
    "$HERE/reasm.c" "$ROOT/acars_reasm.c" -o "$TMP/reasm" $LA_LIBS -ldl ||
    die "build"

# Link-time provenance (ldd), for the harness and the binary.
check_linked() {  # check_linked NAME FILE -> sets LINKED (no subshell, so die exits)
    lib=$(ldd "$2" | awk '/libacars-2/ {print $3}')
    [ -n "$lib" ] && [ -e "$lib" ] || die "$1: no libacars-2 resolved by ldd"
    LINKED=$(readlink -f "$lib")
    echo "$1: libacars $lib -> $LINKED (sha256 $(sha256sum "$LINKED" | cut -c1-16)…)"
    [ -z "$EXPECT_LIB" ] || [ "$LINKED" = "$EXPECT_LIB" ] ||
        die "$1 resolves $LINKED, not the requested $EXPECT_LIB"
}
check_linked harness "$TMP/reasm"
HARNESS_LIB=$LINKED

printf 'signed-integer-overflow:la_hash_string\n' > "$TMP/ubsan.supp"  # libacars hash.c, upstream
export UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:suppressions=$TMP/ubsan.supp
for mode in satcom default; do
    "$TMP/reasm" $mode > "$TMP/$mode.txt" 2> "$TMP/$mode.err" ||
        { cat "$TMP/$mode.err"; die "reasm $mode exited non-zero"; }
    # Run-time provenance: the file dladdr() named must be the one ldd resolved.
    loaded=$(sed -n 's/^libacars loaded from //p' "$TMP/$mode.err")
    [ -n "$loaded" ] && [ "$(readlink -f "$loaded")" = "$HARNESS_LIB" ] ||
        die "reasm $mode loaded '${loaded:-?}' at run time, expected $HARNESS_LIB"
    ! grep -Eq "runtime error|AddressSanitizer|LeakSanitizer" "$TMP/$mode.err" ||
        { cat "$TMP/$mode.err"; die "reasm $mode: sanitizer report"; }
    diff -u "$HERE/expected-$mode.txt" "$TMP/$mode.txt" || die "reasm $mode: unexpected statuses"
    echo "ok   reasm $mode: $(($(wc -l < "$TMP/$mode.txt") - 1)) cases, $(sed -n 's/^libacars \([0-9].*\)/libacars \1/p' "$TMP/$mode.err") loaded from $loaded"
done

if [ -n "$BINARY" ]; then
    check_linked binary "$BINARY"
    BINARY_LIB=$LINKED
    # Zero samples are enough to reach the Aero startup path; the binary must
    # then reach end of input and exit 0 within the time limit. GNU timeout
    # sends SIGTERM after RUN_TIMEOUT and SIGKILL RUN_KILL_AFTER seconds later,
    # so a process ignoring SIGTERM cannot hang the runner (exit 137).
    head -c 4000000 /dev/zero > "$TMP/zero.cf32"
    run() {  # run OUTFILE [ENV...] -> sets RC
        out=$1; shift
        set +e
        env LD_DEBUG=libs LD_DEBUG_OUTPUT="$out.ld" "$@" \
            timeout -k "${RUN_KILL_AFTER:-10}" "${RUN_TIMEOUT:-120}" "$BINARY" \
            -f "$TMP/zero.cf32" --format=cf32 --satellite=4F3 > "$out" 2>&1
        RC=$?
        set -e
        loaded=$(cat "$out.ld".* 2>/dev/null | sed -n 's/.*calling init: \(.*libacars-2[^ ]*\)$/\1/p' | head -1)
        [ -n "$loaded" ] && [ "$(readlink -f "$loaded")" = "$BINARY_LIB" ] ||
            die "binary loaded '${loaded:-?}' at run time, expected $BINARY_LIB"
    }
    # check_run NAME OUTFILE EXPECTED_LINE_REGEX: exit 0, the normal shutdown,
    # and exactly one reassembly diagnostic, which must be the expected one
    # (duplicates and contradictory success/fallback lines are rejected).
    check_run() {
        name=$1 out=$2 want=$3
        diag=$(grep -E 'ACARS reassembly|SATCOM timers' "$out" || true)
        echo "  $diag  [exit $RC]" | sed '2,$s/^/  /'
        [ "$RC" -eq 0 ] || { tail -20 "$out"; die "$name: binary exited $RC (124 = timeout, 137 = killed after timeout)"; }
        grep -q '^Shutting down' "$out" || die "$name: binary did not reach its normal shutdown"
        n=$(printf '%s\n' "$diag" | grep -c . || true)
        [ "$n" -eq 1 ] || die "$name: expected exactly one reassembly diagnostic, got $n"
        printf '%s\n' "$diag" | grep -Eqx "$want" || die "$name: unexpected reassembly diagnostic"
    }
    run "$TMP/prod.out"
    echo "  [libacars loaded from $loaded]"
    check_run "production" "$TMP/prod.out" \
        'libacars [^ ]+: ACARS reassembly active \(SATCOM timers\)'
    echo "ok   production startup selects SATCOM, clean exit"
    $CC -shared -fPIC -o "$TMP/noset.so" "$HERE/preload_noset.c" || die "build preload"
    run "$TMP/noset.out" LD_PRELOAD="$TMP/noset.so"
    check_run "negative control" "$TMP/noset.out" \
        'libacars [^ ]+: ACARS reassembly active, WARNING: SATCOM timers not selected \(acars_bearer=1\)'
    echo "ok   ignored setting is reported, not claimed, clean exit"
fi
echo PASS
