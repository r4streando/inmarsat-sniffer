#!/bin/sh
# Self-tests for tests/acars_reasm/run.sh: each negative case must make the
# runner fail, for the stated reason. Test infrastructure only.
#
# usage: tests/acars_reasm/selftest.sh -l LIBACARS_PREFIX -L OTHER_PREFIX
#   -l  libacars prefix the runner is pointed at
#   -L  a second, different libacars install
#
# Cases:
#   positive          fake binary (production init) exits 0 -> pass
#   crash             SATCOM line, then SIGSEGV          -> fail
#   exit1             SATCOM line, then exit 1           -> fail
#   hang              SATCOM line, then never exits      -> fail (timeout)
#   term_resistant    SATCOM line, ignores SIGTERM       -> fail (killed), bounded
#   fallback_early0   negative control: warning, exit 0 without shutdown -> fail
#   duplicate         the diagnostic printed twice       -> fail
#   contradictory     success line, then a fallback line -> fail
#   wrong_prefix      binary linked to OTHER, -l PREFIX  -> fail
#   runtime_override  LD_LIBRARY_PATH picks OTHER        -> fail
#   missing_headers   -l a prefix without headers        -> fail
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
PREFIX= OTHER=
while getopts l:L: opt; do
    case $opt in l) PREFIX=$OPTARG ;; L) OTHER=$OPTARG ;; *) exit 2 ;; esac
done
[ -n "$PREFIX" ] && [ -n "$OTHER" ] || { echo "usage: $0 -l PREFIX -L OTHER_PREFIX"; exit 2; }
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
CC=${CC:-cc}
fake() {  # fake OUT PREFIX
    $CC -DHAVE_LIBACARS -I"$HERE/../.." -o "$1" "$HERE/fake_binary.c" "$HERE/../../acars_reasm.c" \
        -I"$2/include/libacars-2" \
        -L"$2/lib" -Wl,-rpath,"$2/lib" -lacars-2
}
fake "$TMP/fake" "$PREFIX"
fake "$TMP/fake_other" "$OTHER"
mkdir -p "$TMP/noheaders/lib"

pass=0 fail=0
case_() {  # case_ NAME EXPECT(0|1) PATTERN COMMAND...
    name=$1 expect=$2 pattern=$3; shift 3
    set +e
    out=$("$@" 2>&1); rc=$?
    set -e
    got=$([ "$rc" -eq 0 ] && echo 0 || echo 1)
    if [ "$got" = "$expect" ] && printf '%s\n' "$out" | grep -q -- "$pattern"; then
        echo "ok   $name (exit $rc): $(printf '%s\n' "$out" | grep -- "$pattern" | head -1)"
        pass=$((pass + 1))
    else
        echo "FAIL $name (exit $rc, expected $( [ "$expect" = 0 ] && echo 0 || echo non-zero ))"
        printf '%s\n' "$out" | tail -5 | sed 's/^/     /'
        fail=$((fail + 1))
    fi
}
R="$HERE/run.sh -n -l $PREFIX"
case_ positive         0 '^PASS'                                   env FAKE_MODE=ok    $R -p "$TMP/fake"
case_ crash            1 'binary exited 139'                       env FAKE_MODE=crash $R -p "$TMP/fake"
case_ exit1            1 'binary exited 1'                         env FAKE_MODE=exit1 $R -p "$TMP/fake"
case_ hang             1 'binary exited 124'                       env FAKE_MODE=hang RUN_TIMEOUT=3 $R -p "$TMP/fake"
start=$(date +%s)
case_ term_resistant   1 'binary exited 137'                       env FAKE_MODE=termhang RUN_TIMEOUT=2 RUN_KILL_AFTER=2 $R -p "$TMP/fake"
elapsed=$(( $(date +%s) - start ))
if [ "$elapsed" -le 30 ]; then echo "ok   term_resistant bounded (${elapsed}s)"; pass=$((pass + 1));
else echo "FAIL term_resistant took ${elapsed}s"; fail=$((fail + 1)); fi
case_ fallback_early0  1 'negative control: binary did not reach its normal shutdown' env FAKE_MODE=fallback_early0 $R -p "$TMP/fake"
case_ duplicate        1 'production: expected exactly one reassembly diagnostic, got 2' env FAKE_MODE=dup $R -p "$TMP/fake"
case_ contradictory    1 'production: expected exactly one reassembly diagnostic, got 2' env FAKE_MODE=contradict $R -p "$TMP/fake"
case_ wrong_prefix     1 'binary resolves .*, not the requested'   env FAKE_MODE=ok    $R -p "$TMP/fake_other"
case_ runtime_override 1 'resolves .*, not the requested'          env LD_LIBRARY_PATH="$OTHER/lib" $R
case_ missing_headers  1 'requested libacars headers missing'      "$HERE/run.sh" -n -l "$TMP/noheaders"
echo "selftest: $pass passed, $fail failed"
[ "$fail" -eq 0 ]
