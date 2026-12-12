#!/bin/sh
# Offline regression tests for the ACARS sublabel/MFI JSON fields.
# No SDR, no RF, no network beyond loopback UDP.
#
# usage: tests/acars_meta/run.sh [-l LIBACARS_PREFIX] [-b BASE_REF] [-n]
#   -l  libacars install prefix (has include/libacars-2 and lib/). Both
#       drivers must then link AND load PREFIX/lib/libacars-2.so.2 (after
#       resolving symlinks); any other library fails the run.
#       Default: found with pkg-config libacars-2.
#   -b  base commit for the golden diff (default 3d8e832)
#   -n  build without sanitizers (default: ASan + UBSan)
#
# Exit status 0 only if the unit checks, the golden diff and the
# sanitizers all pass. tests/acars_meta/selftest.sh checks that the
# runner itself fails where it should.
#
# Test-only hook: SELFTEST_TRAILING_NUL=1 builds the head driver with a
# sendto() wrapper that corrupts one datagram (used by selftest.sh).
set -eu

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
BASE_REF=3d8e832
PREFIX=
SAN="-fsanitize=address,undefined -fno-omit-frame-pointer"
while getopts l:b:n opt; do
    case $opt in
    l) PREFIX=$OPTARG ;;
    b) BASE_REF=$OPTARG ;;
    n) SAN= ;;
    *) exit 2 ;;
    esac
done

die() { echo "FAIL: $*"; exit 1; }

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

# Base tree for the golden diff, straight from git (no checkout needed).
mkdir "$TMP/base"
git -C "$ROOT" archive "$BASE_REF" feed.c feed.h aero_decode.h stdc_decode.h \
    blocking_queue.h fair_lock.h acars_position.c acars_position.h \
    waypoint_db.c waypoint_db.h learned_waypoints.c learned_waypoints.h \
    | tar -x -C "$TMP/base"

cat > "$TMP/bq.c" <<'EOF'
#define C_FEK_BLOCKING_QUEUE_IMPLEMENTATION
#define C_FEK_FAIR_LOCK_IMPLEMENTATION
#include "blocking_queue.h"
EOF

CC=${CC:-cc}
CFLAGS="-std=gnu11 -g -O1 -Wall -Wextra $SAN"
WRAP="-Wl,--wrap=clock_gettime,--wrap=time"

build() {  # build OUT TREE EXTRA_DEFS LINK_EXTRA SOURCES...
    out=$1; tree=$2; defs=$3; link=$4; shift 4
    # shellcheck disable=SC2086
    $CC $CFLAGS $defs -I"$HERE" -I"$tree" $LA_CFLAGS "$@" "$TMP/bq.c" \
        "$tree/feed.c" -o "$out" $link $LA_LIBS -lpthread -lm
}

echo "base: $BASE_REF  head: $(git -C "$ROOT" rev-parse --short HEAD)$(git -C "$ROOT" diff --quiet HEAD -- . || echo ' (+ working tree changes)')"

build "$TMP/unit"        "$ROOT"     ""            ""      "$HERE/unit.c"
POS_SRC="acars_position.c waypoint_db.c learned_waypoints.c"
SELFTEST_DEFS= SELFTEST_LINK=
if [ "${SELFTEST_TRAILING_NUL:-}" = 1 ]; then
    SELFTEST_DEFS=-DSELFTEST_TRAILING_NUL SELFTEST_LINK=-Wl,--wrap=sendto
fi
build "$TMP/driver_new"  "$ROOT"     "-DHAVE_META $SELFTEST_DEFS" "$WRAP $SELFTEST_LINK -ldl" "$HERE/feed_driver.c" \
    $(for f in $POS_SRC; do echo "$ROOT/$f"; done)
build "$TMP/driver_base" "$TMP/base" ""            "$WRAP -ldl" "$HERE/feed_driver.c" \
    $(for f in $POS_SRC; do echo "$TMP/base/$f"; done)

# Provenance of the libacars actually linked and loaded. With -l, both
# drivers must resolve exactly the requested shared object; checked here
# (link time, via ldd) and again after the run (dladdr at run time).
LIB_ASAN=0
for d in driver_new driver_base; do
    lib=$(ldd "$TMP/$d" | awk '/libacars-2/ {print $3}')
    [ -n "$lib" ] && [ -e "$lib" ] || die "$d: no libacars-2 resolved by ldd"
    real=$(readlink -f "$lib")
    inst=
    nm -D "$real" 2>/dev/null | grep -q '__asan_' && { inst="$inst asan"; LIB_ASAN=1; }
    nm -D "$real" 2>/dev/null | grep -q '__ubsan_' && inst="$inst ubsan"
    echo "$d: libacars $lib -> $real"
    echo "    sha256 $(sha256sum "$real" | cut -d' ' -f1)  instrumentation:${inst:- none}"
    if [ -n "$EXPECT_LIB" ] && [ "$real" != "$EXPECT_LIB" ]; then
        die "$d resolves $real, not the requested $EXPECT_LIB"
    fi
    eval "RESOLVED_$d=\$real"
done
[ "$RESOLVED_driver_new" = "$RESOLVED_driver_base" ] ||
    die "drivers resolve different libraries: $RESOLVED_driver_new vs $RESOLVED_driver_base"

# libacars itself trips UBSan (signed overflow in its string hash,
# la_hash_string in hash.c) when it is built with -fsanitize=undefined;
# that is not this code. The suppression matches that one function.
printf 'signed-integer-overflow:la_hash_string\n' > "$TMP/ubsan.supp"
# detect_stack_use_after_return=0: with an ASan-instrumented libacars, the
# asn1c stack-depth check (ASN__STACK_OVERFLOW_CHECK, which compares stack
# addresses) misfires on ASan's fake stack frames and every CPDLC decode
# fails with "err":true, including libacars' own examples. That is a
# libacars/asn1c + ASan interaction, not a decode result to test.
# It is only needed for the drivers, and only when libacars itself is
# ASan-instrumented; the unit test (no libacars) and drivers against a
# plain libacars keep use-after-return detection on.
ASAN_BASE=detect_leaks=1:halt_on_error=1
DRIVER_UAR=1
[ "$LIB_ASAN" = 1 ] && DRIVER_UAR=0
export UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:suppressions=$TMP/ubsan.supp
if [ -n "$SAN" ]; then
    echo "asan: unit detect_stack_use_after_return=1, drivers detect_stack_use_after_return=$DRIVER_UAR"
fi

rc=0
ASAN_OPTIONS=$ASAN_BASE:detect_stack_use_after_return=1 "$TMP/unit" > "$TMP/unit.txt" 2> "$TMP/unit.err" || rc=1
cat "$TMP/unit.txt"
export ASAN_OPTIONS=$ASAN_BASE:detect_stack_use_after_return=$DRIVER_UAR
"$TMP/driver_new"  > "$TMP/new.txt"  2> "$TMP/new.err"  || { echo "driver_new failed"; cat "$TMP/new.err"; rc=1; }
"$TMP/driver_base" > "$TMP/base.txt" 2> "$TMP/base.err" || { echo "driver_base failed"; cat "$TMP/base.err"; rc=1; }
sed -n 's/^# /driver_new: /p' "$TMP/new.err"
sed -n 's/^# /driver_base: /p' "$TMP/base.err"
# Run-time provenance: the file dladdr() named must be the one ldd resolved.
for d in new base; do
    loaded=$(sed -n 's/^# libacars loaded from //p' "$TMP/$d.err")
    if [ -n "$loaded" ]; then loaded=$(readlink -f "$loaded"); fi
    [ "$loaded" = "$RESOLVED_driver_new" ] || {
        echo "FAIL: driver_$d loaded '${loaded:-?}' at run time, expected $RESOLVED_driver_new"; rc=1; }
done
python3 "$HERE/check_output.py" "$TMP/new.txt" "$TMP/base.txt" || rc=1

if grep -E "runtime error|AddressSanitizer|LeakSanitizer" "$TMP"/*.err >/dev/null 2>&1; then
    rc=1
    echo "sanitizer findings:"; grep -E "runtime error|Sanitizer" "$TMP"/*.err; rc=1
fi
echo "feed log lines (new build):"
grep '^feed:' "$TMP/new.err" | sed 's/^/  /' || true

if [ "${KEEP_OUTPUT:-}" ]; then cp "$TMP/new.txt" "$TMP/base.txt" "$TMP/new.err" "$KEEP_OUTPUT"/; fi
[ $rc -eq 0 ] && echo "PASS" || echo "FAIL"
exit $rc
