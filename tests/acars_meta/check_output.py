#!/usr/bin/env python3
"""Check feed_driver output: JSON validity, expected sublabel/mfi, and a
byte-for-byte golden diff against the base build.

usage: check_output.py NEW.txt BASE.txt

Golden rule: removing the top-level ,"sublabel":"…" and ,"mfi":"…" keys
from each new record must give exactly the base record, and the legacy
JAERO text output must be identical.
"""
import json
import re
import sys

NO = None  # no sublabel / mfi keys expected
NOT_EMITTED = "not-emitted"

# name -> (sublabel, mfi, tree)   tree: True / False / None (don't care)
EXPECT = {
    "ul_sublabel": ("MD", NO, False),
    "ul_sublabel_mfi": ("MD", "A6", False),
    "dl_sublabel": ("M1", NO, False),
    "dl_sublabel_mfi": ("M1", "B6", False),
    "ul_arinc622_cpdlc": ("MD", "AA", True),
    "ul_no_prefix": (NO, NO, False),
    "ul_non_h1_prefix": (NO, NO, False),
    "dl_non_h1_prefix": (NO, NO, False),
    "ul_prefix_too_short": (NO, NO, False),
    "ul_mfi_no_space": ("MD", NO, False),
    "dl_hash_without_B": (NO, NO, False),
    "dl_uplink_style": (NO, NO, False),
    "ul_parsed_as_downlink": (NO, NO, False),
    "ul_quote_backslash": ('"\\', '\\"', False),
    "mb_dl_frag1": NOT_EMITTED,
    "mb_dl_frag2_final": (NO, NO, False),
    "mb_dl2_frag1": NOT_EMITTED,
    "mb_dl2_frag2_prefixlike": (NO, NO, False),
    "mb_ul_fragA": NOT_EMITTED,
    "mb_ul_fragB_final": (NO, NO, False),
    "esc_4095_quotes": ("MD", "A6", False),
    "esc_crlf_heavy": ("MD", NO, False),
    "esc_ctrl_in_text": (NO, NO, False),
    "esc_ctrl_in_meta": ("\x01\x1f", '"\\', False),
    "esc_non_ascii_meta": (NO, NO, False),
    "mfi_without_sublabel": (NO, NO, False),
    "empty_ack": (NO, NO, False),
    "boundary_tree_8163": ("MD", "A6", True),
    "boundary_tree_8164": ("MD", "A6", True),
    "boundary_tree_8165": (NO, NO, True),
    "boundary_tree_8190": (NO, NO, True),
    "boundary_tree_8191": (NO, NO, True),
    "boundary_tree_8192": ("MD", "A6", False),
    "boundary_tree_8193": ("MD", "A6", False),
    "boundary_tree_9500": ("MD", "A6", False),
    "boundary_notree_8163": ("MD", "A6", False),
    "boundary_notree_8164": ("MD", "A6", False),
    "boundary_notree_8165": (NO, NO, False),
    "boundary_notree_8190": (NO, NO, False),
    "boundary_notree_8191": (NO, NO, False),
    "boundary_notree_8192": "dropped",
    "boundary_notree_8193": "dropped",
    "boundary_both_dropped": (NO, NO, False),
}
# libacars text after extraction, where the test cares about it
EXPECT_TEXT = {
    "ul_sublabel": "HELLO WORLD",
    "ul_sublabel_mfi": "FREE TEXT",
    "dl_sublabel_mfi": "REQ",
    "ul_mfi_no_space": "/A6X",
    "ul_parsed_as_downlink": "- #MD/A6 X",
    "mb_dl_frag2_final": "PART ONE PART TWO",
    "mb_dl2_frag2_prefixlike": "FIRST TAIL",  # existing libacars behaviour
    "mb_ul_fragB_final": "UPLINK PART1 UPLINK PART2",
}

STR = r'"(?:[^"\\]|\\.)*"'
META_RE = re.compile(r'("msg_text":' + STR + r')(,"sublabel":' + STR + r')?(,"mfi":' + STR + r')?')


def parse(path):
    blocks, cur = {}, None
    order = []
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.rstrip("\n")
            if line.startswith("== "):
                cur = line[3:]
                order.append(cur)
                blocks[cur] = {}
            elif line.startswith("JSON "):
                blocks[cur]["json"] = line[5:]
            elif line.startswith("JAERO "):
                blocks[cur]["jaero"] = line[6:]
            elif line.startswith("FIXTURE-ERROR"):
                blocks[cur]["error"] = line
    return order, blocks


def strip_meta(raw):
    return META_RE.sub(lambda m: m.group(1), raw, count=1)


def main():
    new_order, new = parse(sys.argv[1])
    base_order, base = parse(sys.argv[2])
    fails = []
    checks = 0

    def check(cond, msg):
        nonlocal checks
        checks += 1
        if not cond:
            fails.append(msg)

    check(new_order == base_order, "fixture order differs from base")
    check(set(new_order) == set(EXPECT), "fixture list != expectation list: %s"
          % sorted(set(new_order) ^ set(EXPECT)))

    for name in new_order:
        n, b = new[name], base.get(name, {})
        exp = EXPECT.get(name)
        check("error" not in n, f"{name}: {n.get('error')}")
        rawj = n.get("json", "")
        # 1. golden diff and legacy output
        if rawj.startswith("("):
            check(rawj == b.get("json"), f"{name}: new {rawj!r} base {b.get('json')!r}")
        else:
            check(strip_meta(rawj) == b.get("json"),
                  f"{name}: record differs from base beyond sublabel/mfi")
        check(n.get("jaero") == b.get("jaero"), f"{name}: legacy JAERO output differs")
        # 2. expectations
        if exp == NOT_EMITTED:
            check(rawj.startswith("(not emitted"), f"{name}: expected not emitted")
            continue
        if exp == "dropped":
            check(rawj == "(none)", f"{name}: expected dropped (as before)")
            continue
        try:
            obj = json.loads(rawj)
        except Exception as e:  # noqa: BLE001
            check(False, f"{name}: invalid JSON: {e}")
            continue
        check(len(rawj) <= 8191, f"{name}: record longer than the buffer")
        acars = obj["isu"]["acars"]
        sub, mfi, tree = exp
        check(acars.get("sublabel") == sub, f"{name}: sublabel {acars.get('sublabel')!r} want {sub!r}")
        check(acars.get("mfi") == mfi, f"{name}: mfi {acars.get('mfi')!r} want {mfi!r}")
        check(("mfi" not in acars) or ("sublabel" in acars), f"{name}: mfi without sublabel")
        if tree is not None:
            check(("arinc622" in acars) == tree, f"{name}: arinc622 present={'arinc622' in acars} want {tree}")
        keys = list(acars)
        if "sublabel" in acars:
            i = keys.index("msg_text")
            check(keys[i + 1] == "sublabel", f"{name}: sublabel not right after msg_text")
        if name in EXPECT_TEXT:
            check(acars.get("msg_text") == EXPECT_TEXT[name],
                  f"{name}: msg_text {acars.get('msg_text')!r}")
        check(obj["app"]["name"] == "JAERO", f"{name}: app.name")

    for f in fails:
        print("FAIL", f)
    print(f"check_output: {len(new_order)} fixtures, {checks} checks, {len(fails)} failures")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
