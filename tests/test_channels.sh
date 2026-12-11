#!/bin/sh
# Regression tests for --channels, using --dry-run (no SDR needed).
# Usage: tests/test_channels.sh path/to/inmarsat-sniffer
set -u
BIN=${1:-./inmarsat-sniffer}
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
head -c 65536 /dev/zero > "$TMP/z.cu8"
FILE="-f $TMP/z.cu8 --format=cu8"
pass=0; fail=0

expect() {   # expect "description" "expected stdout" args...
    desc=$1; want=$2; shift 2
    got=$("$BIN" "$@" --dry-run 2>/dev/null); rc=$?
    if [ $rc -eq 0 ] && [ "$got" = "$want" ]; then
        pass=$((pass+1)); echo "ok   $desc"
    else
        fail=$((fail+1)); echo "FAIL $desc"; echo "     want: $want"; echo "     got:  $got (exit $rc)"
    fi
}
expect_fail() {   # expect_fail "description" args...
    desc=$1; shift
    if "$BIN" "$@" --dry-run >/dev/null 2>&1; then
        fail=$((fail+1)); echo "FAIL $desc (expected an error)"
    else
        pass=$((pass+1)); echo "ok   $desc"
    fi
}

ALL4F3=1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17

# File replay: --channels must not move the recording's centre/rate.
expect "file: default 4F3 geometry" \
    "mode=aero center=1545548750 rate=2400000 channels=$ALL4F3" \
    $FILE --satellite=4F3 --skip-c-channel
expect "file: --channels=17 keeps the same geometry" \
    "mode=aero center=1545548750 rate=2400000 channels=17" \
    $FILE --satellite=4F3 --skip-c-channel --channels=17
expect "file: --channels=18 with C-channels kept" \
    "mode=aero center=1544507500 rate=3768000 channels=18" \
    $FILE --satellite=4F3 --channels=18
expect "file: --mode=auto keeps the recording geometry" \
    "mode=full center=1541888750 rate=10053000 channels=1" \
    $FILE --satellite=4F3 --mode=auto --channels=1

# Input validation.
expect_fail "empty entry 1,,5"        $FILE --satellite=4F3 --channels=1,,5
expect_fail "trailing comma 1,"       $FILE --satellite=4F3 --channels=1,
expect_fail "backwards range 5-3"     $FILE --satellite=4F3 --channels=5-3
expect_fail "unknown id 63"           $FILE --satellite=4F3 --channels=1,63
expect_fail "unknown id with --feed"  $FILE --feed --satellite=4F3 --channels=63
expect_fail "no --satellite"          $FILE --channels=1
expect_fail "C-channel vs --skip-c"   $FILE --satellite=4F3 --skip-c-channel --channels=18

# Native RTL-SDR planning (only if this build has RTL-SDR).
if "$BIN" -i rtl-0 --satellite=4F3 --dry-run >/dev/null 2>&1; then
    RTL="-i rtl-0"
    expect "rtl: default 4F3" \
        "mode=aero center=1545548750 rate=1536000 channels=$ALL4F3" \
        $RTL --satellite=4F3
    expect "rtl: --channels=1-13 keeps the default tuning" \
        "mode=aero center=1545548750 rate=1536000 channels=1,2,3,4,5,6,7,8,9,10,11,12,13" \
        $RTL --satellite=4F3 --channels=1-13
    expect "rtl: --mode=auto --channels=1 resolves to aero" \
        "mode=aero center=1545548750 rate=1536000 channels=1" \
        $RTL --satellite=4F3 --mode=auto --channels=1
    expect "rtl: --channels=18 tunes to the C cluster" \
        "mode=aero center=1542965000 rate=1536000 channels=18" \
        $RTL --satellite=4F3 --channels=18
    expect "rtl: --channels=18 -r 1536000 same as without -r" \
        "mode=aero center=1542965000 rate=1536000 channels=18" \
        $RTL --satellite=4F3 --channels=18 -r 1536000
    expect "rtl: explicit -c is honoured" \
        "mode=aero center=1545100000 rate=1536000 channels=1" \
        $RTL --satellite=4F3 --channels=1 -c 1545100000
    expect_fail "rtl: mixed C + P/H+ too wide" $RTL --satellite=4F3 --channels=1,18
    expect "rtl: AF1 mixed pair around explicit -c/-r" \
        "mode=aero center=1546085000 rate=1024000 channels=5,6" \
        $RTL --satellite=AF1 --channels=5,6 -c 1546085000 -r 1024000
    expect "rtl: AF1 mixed pair, auto tuning" \
        "mode=aero center=1545653750 rate=1536000 channels=5,6" \
        $RTL --satellite=AF1 --channels=5,6
    expect_fail "rtl: mixed pair outside explicit -c/-r" \
        $RTL --satellite=AF1 --channels=1,6 -c 1546085000 -r 1024000
else
    echo "skip RTL-SDR cases (built without RTL-SDR)"
fi

echo "$pass passed, $fail failed"
[ $fail -eq 0 ]
