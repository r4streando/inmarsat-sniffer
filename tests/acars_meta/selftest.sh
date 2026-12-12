#!/bin/sh
# Self-tests for the offline runner: each negative case must make
# run.sh fail, for the stated reason. Test infrastructure only.
#
# usage: tests/acars_meta/selftest.sh -l LIBACARS_PREFIX [-L OTHER_PREFIX]
#   -l  libacars prefix the runner is pointed at
#   -L  a second, different libacars install that stands in for a
#       "system" library (enables the fallback / override cases)
#
# Cases:
#   positive            run.sh -n -l PREFIX passes
#   trailing_nul        one JSON datagram carries a trailing NUL (the
#                       review's wire mutation) -> detected
#   failed_probe        the boundary length probe fails -> the driver
#                       stops before computing any padding
#   empty_lib_dir       -l prefix with headers but an empty lib/, while a
#                       usable libacars is on LIBRARY_PATH/LD_LIBRARY_PATH
#                       -> refused instead of silently using that one
#   runtime_override    -l PREFIX, but LD_LIBRARY_PATH makes the loader
#                       pick OTHER_PREFIX -> refused
set -u

HERE=$(cd "$(dirname "$0")" && pwd)
PREFIX= OTHER=
while getopts l:L: opt; do
    case $opt in
    l) PREFIX=$OPTARG ;;
    L) OTHER=$OPTARG ;;
    *) exit 2 ;;
    esac
done
[ -n "$PREFIX" ] || { echo "usage: $0 -l PREFIX [-L OTHER_PREFIX]"; exit 2; }

TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
pass=0 fail=0

# case NAME EXPECT(pass|fail) PATTERN -- command...
case_() {
    name=$1 want=$2 pattern=$3; shift 4
    "$@" > "$TMP/$name.log" 2>&1
    rc=$?
    if [ "$want" = pass ]; then
        ok=$([ $rc -eq 0 ] && echo 1 || echo 0)
    else
        ok=$([ $rc -ne 0 ] && grep -q -- "$pattern" "$TMP/$name.log" && echo 1 || echo 0)
    fi
    if [ "$ok" = 1 ]; then
        pass=$((pass + 1)); echo "ok   $name (exit $rc): $(grep -m1 -- "$pattern" "$TMP/$name.log")"
    else
        fail=$((fail + 1)); echo "FAIL $name (exit $rc)"; tail -15 "$TMP/$name.log" | sed 's/^/     /'
    fi
}

case_ positive pass "^PASS" -- "$HERE/run.sh" -n -l "$PREFIX"

case_ trailing_nul fail "NUL byte at offset" -- \
    env SELFTEST_TRAILING_NUL=1 "$HERE/run.sh" -n -l "$PREFIX"

case_ failed_probe fail "FIXTURE-SETUP-ERROR: length probe" -- \
    env FEED_DRIVER_FAIL_PROBE=1 "$HERE/run.sh" -n -l "$PREFIX"

mkdir -p "$TMP/emptyprefix/lib" "$TMP/emptyprefix/include"
cp -r "$PREFIX/include/libacars-2" "$TMP/emptyprefix/include/"
if [ -n "$OTHER" ]; then
    case_ empty_lib_dir fail "requested libacars missing" -- \
        env LIBRARY_PATH="$OTHER/lib" LD_LIBRARY_PATH="$OTHER/lib" \
        "$HERE/run.sh" -n -l "$TMP/emptyprefix"
    case_ runtime_override fail "not the requested" -- \
        env LD_LIBRARY_PATH="$OTHER/lib" "$HERE/run.sh" -n -l "$PREFIX"
else
    case_ empty_lib_dir fail "requested libacars missing" -- \
        "$HERE/run.sh" -n -l "$TMP/emptyprefix"
    echo "skip runtime_override (needs -L OTHER_PREFIX)"
fi

echo "selftest: $pass passed, $fail failed"
[ $fail -eq 0 ]
