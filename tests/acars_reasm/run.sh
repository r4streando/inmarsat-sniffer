#!/bin/sh
# Offline check of the libacars SATCOM reassembly timeout profile (issue #5).
# No SDR, no RF, no network, no wall-clock sleeps.
#
# usage: tests/acars_reasm/run.sh [-l LIBACARS_PREFIX] [-p BINARY] [-n]
#   -l  libacars install prefix (include/libacars-2, lib/); default: pkg-config
#   -p  a built inmarsat-sniffer (with libacars): also check that its real
#       startup path reports SATCOM timers, and that it does not when the
#       setting is silently ignored (LD_PRELOAD negative control)
#   -n  build without sanitizers (default: ASan + UBSan)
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

if [ -n "$PREFIX" ]; then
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
    "$HERE/reasm.c" "$ROOT/acars_reasm.c" -o "$TMP/reasm" $LA_LIBS ||
    die "build"

for mode in satcom default; do
    "$TMP/reasm" $mode > "$TMP/$mode.txt" 2> "$TMP/$mode.err" ||
        { cat "$TMP/$mode.err"; die "reasm $mode exited non-zero"; }
    grep -q '^libacars ' "$TMP/$mode.err" && sed -n 's/^/  /;/^  libacars /p' "$TMP/$mode.err" | head -1
    diff -u "$HERE/expected-$mode.txt" "$TMP/$mode.txt" || die "reasm $mode: unexpected statuses"
    echo "ok   reasm $mode ($(($(wc -l < "$TMP/$mode.txt") - 1)) cases)"
done

if [ -n "$BINARY" ]; then
    # Zero samples are enough to reach the Aero startup path and then hit EOF.
    head -c 4000000 /dev/zero > "$TMP/zero.cf32"
    run() { timeout 120 "$@" -f "$TMP/zero.cf32" --format=cf32 --satellite=4F3 2>&1 |
            grep 'ACARS reassembly active' || true; }
    line=$(run "$BINARY")
    echo "  $line"
    case $line in
    *"ACARS reassembly active (SATCOM timers)") echo "ok   production startup selects SATCOM" ;;
    *) die "production startup did not report SATCOM timers" ;;
    esac
    # shellcheck disable=SC2086
    $CC -shared -fPIC -o "$TMP/noset.so" "$HERE/preload_noset.c" || die "build preload"
    line=$(LD_PRELOAD="$TMP/noset.so" run "$BINARY")
    echo "  $line"
    case $line in
    *"WARNING: SATCOM timers not selected (acars_bearer=1)") echo "ok   ignored setting is reported, not claimed" ;;
    *) die "negative control: expected a warning with acars_bearer=1" ;;
    esac
fi
echo PASS
