#!/bin/sh
# Offline regression tests for the ACARS sublabel/MFI JSON fields.
# No SDR, no RF, no network beyond loopback UDP.
#
# usage: tests/acars_meta/run.sh [-l LIBACARS_PREFIX] [-b BASE_REF] [-n]
#   -l  libacars install prefix (has include/libacars-2 and lib/);
#       default: found with pkg-config libacars-2
#   -b  base commit for the golden diff (default 3d8e832)
#   -n  build without sanitizers (default: ASan + UBSan)
#
# Exit status 0 only if the unit checks, the golden diff and the
# sanitizers all pass.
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

if [ -n "$PREFIX" ]; then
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
build "$TMP/driver_new"  "$ROOT"     "-DHAVE_META" "$WRAP -ldl" "$HERE/feed_driver.c" \
    $(for f in $POS_SRC; do echo "$ROOT/$f"; done)
build "$TMP/driver_base" "$TMP/base" ""            "$WRAP -ldl" "$HERE/feed_driver.c" \
    $(for f in $POS_SRC; do echo "$TMP/base/$f"; done)

# Provenance of the libacars actually linked and loaded.
for d in driver_new driver_base; do
    lib=$(ldd "$TMP/$d" | awk '/libacars-2/ {print $3}')
    real=$(readlink -f "$lib")
    inst=
    nm -D "$real" 2>/dev/null | grep -q '__asan_' && inst="$inst asan"
    nm -D "$real" 2>/dev/null | grep -q '__ubsan_' && inst="$inst ubsan"
    echo "$d: libacars $lib -> $real"
    echo "    sha256 $(sha256sum "$real" | cut -d' ' -f1)  instrumentation:${inst:- none}"
done

# libacars itself trips UBSan (signed overflow in its string hash,
# la_hash_string in hash.c) when it is built with -fsanitize=undefined;
# that is not this code. The suppression matches that one function.
printf 'signed-integer-overflow:la_hash_string\n' > "$TMP/ubsan.supp"
# detect_stack_use_after_return=0: with an ASan-instrumented libacars, the
# asn1c stack-depth check (ASN__STACK_OVERFLOW_CHECK, which compares stack
# addresses) misfires on ASan's fake stack frames and every CPDLC decode
# fails with "err":true, including libacars' own examples. That is a
# libacars/asn1c + ASan interaction, not a decode result to test.
export ASAN_OPTIONS=detect_leaks=1:halt_on_error=1:detect_stack_use_after_return=0
export UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:suppressions=$TMP/ubsan.supp

rc=0
"$TMP/unit" || rc=1
"$TMP/driver_new"  > "$TMP/new.txt"  2> "$TMP/new.err"  || { echo "driver_new failed"; cat "$TMP/new.err"; rc=1; }
"$TMP/driver_base" > "$TMP/base.txt" 2> "$TMP/base.err" || { echo "driver_base failed"; cat "$TMP/base.err"; rc=1; }
sed -n 's/^# /driver_new: /p' "$TMP/new.err"
sed -n 's/^# /driver_base: /p' "$TMP/base.err"
python3 "$HERE/check_output.py" "$TMP/new.txt" "$TMP/base.txt" || rc=1

if grep -E "runtime error|AddressSanitizer|LeakSanitizer" "$TMP"/*.err >/dev/null 2>&1; then
    echo "sanitizer findings:"; grep -E "runtime error|Sanitizer" "$TMP"/*.err; rc=1
fi
echo "feed log lines (new build):"
grep '^feed:' "$TMP/new.err" | sed 's/^/  /' || true

if [ "${KEEP_OUTPUT:-}" ]; then cp "$TMP/new.txt" "$TMP/base.txt" "$TMP/new.err" "$KEEP_OUTPUT"/; fi
[ $rc -eq 0 ] && echo "PASS" || echo "FAIL"
exit $rc
