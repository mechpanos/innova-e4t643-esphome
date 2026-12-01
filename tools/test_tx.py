#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""test_tx.py - checks on a PC the tail the transmitter (esphome/fancoil_tx.h) will send, before any flashing.

    python3 tools/test_tx.py captures/2026-12-01_no_display.log.gz captures/2026-12-01_no_display_unit_off.log.gz [name=value ...]

What it checks:
 1. The transmitter's pattern for each key is the one recorded from the real display (tools/key_tails.json).
 2. For every frame WITHOUT a tail in the capture and for every key: with the transmitter's tail laid over the board's
    burst, the firmware's decoder reads it as idle or as the right key, and the 56 data bits are unchanged.
 3. The same if the transistor is slow to let the line go (delay_rel_us), with and without compensation (rel_adv_us).
 4. If the capture has frames of a unit that is OFF (a short and a long burst): with the tail laid over the pair, the
    decoder still says "unit off" and reads the key.

What it does NOT check: the interrupt on the ESP32 (timing on real hardware), the transistor, and whether the board
accepts the tail. On the unit, the decoder read back tails that the board ignored (docs/PROTOCOL.md section 14).
"""
import sys, os, json, subprocess, tempfile, re
HERE = os.path.dirname(os.path.abspath(__file__))
ESPHOME = os.path.join(HERE, "..", "esphome")
sys.path.insert(0, HERE)
import fcwave

args = sys.argv[1:]
logs = [a for a in args if "=" not in a]
opts = [a for a in args if "=" in a]
if not logs: sys.exit(__doc__)

# 1) the patterns
src = open(os.path.join(ESPHOME, "fancoil_tx.h"), encoding="utf-8").read()
pats = re.findall(r'^\s*"1" "([01]{16})" "([01]+)",\s*// (.+)$', src, re.M)
names = {"fan auto": "fan auto", "fan night": "fan night", "fan low": "fan low", "fan high": "fan high",
         "mode (heat/cool)": "mode (heat/cool)", "+": "+", "-": "-", "on/off": "on/off"}
K = json.load(open(os.path.join(HERE, "key_tails.json"), encoding="utf-8"))
bad = 0
print("PATTERNS (transmitter vs. recordings of the display):")
for code, cont, name in pats:
    name = name.strip()
    if name == "idle":
        ok = code == "0010000000000000" and cont == "11111100000"      # PROTOCOL section 5
        print("  %-17s %s" % (name, "same" if ok else "DIFFERENT")); bad += not ok; continue
    k = K[names[name]]
    shape = "".join(("1" if s[0] == "H" else "0") * int(s[1:]) for s in k["shape"].split())
    mine = "1" + code + cont
    ok = k["bits"] == code and shape == mine
    print("  %-17s %s   (%d frames, %d touches in the recordings)" % (name, "same" if ok else "DIFFERENT: %s != %s" % (mine, shape), k["frames"], k["touches"]))
    bad += not ok
if len(pats) != 9: print("  FOUND %d patterns instead of 9" % len(pats)); bad += 1

# 2) and 3) the tail on top of the frames
exe = os.path.join(tempfile.gettempdir(), "fancoil_test_tx")
subprocess.check_call(["g++", "-O2", "-std=c++17", "-Wall", "-I", ESPHOME, os.path.join(HERE, "test_tx.cpp"), "-o", exe])
B = [b for p in logs for b in fcwave.load_bursts(p) if b]
inp = "\n".join(" ".join(map(str, b)) for b in B) + "\n"
labels = ["idle"] + [n.strip() for _, _, n in pats[1:]]
def run(extra, title):
    global bad
    out = subprocess.run([exe] + opts + extra, input=inp, capture_output=True, text=True, check=True).stdout.split("\n")
    print("\n%s" % title)
    for l in out:
        if not l.startswith("K "): continue
        _, k, n, parsed, idle, keyok, same = l.split()
        k, n, parsed, idle, keyok, same = int(k), int(n), int(parsed), int(idle), int(keyok), int(same)
        good = idle if k == 0 else keyok
        print("  %-17s %d frames, parsed %d, read as %s %d, same 56 bits %d   %s" % (
            labels[k], n, parsed, "idle" if k == 0 else "the key", good, same, "" if good == n and same == n else "<<<"))
        if not opts and not extra and (good != n or same != n): bad += 1
    first = True
    for l in out:
        if not l.startswith("O "): continue
        if first: print("  -- unit off, no display (pairs of a short and a long burst) --"); first = False
        k, n, off, keyok, offr = [int(x) for x in l.split()[1:]]
        # the first 3 are needed for the confirmation; after that it must hold in every frame
        good = off >= n - 3 and keyok >= n - 3 and offr == n
        print("  %-17s %d frames, recognised as unit-off frames %d, said \"off\" %d, right key %d   %s" % (labels[k], n, offr, off, keyok, "" if good else "<<<"))
        if not opts and not extra and not good: bad += 1
run([], "THE TRANSMITTER'S TAIL OVER THE FRAMES WITHOUT A TAIL (transistor with no delay):")
if not opts:
    for d in (4, 8):
        run(["delay_rel_us=%d" % d], "IF THE TRANSISTOR LETS THE LINE GO %d us LATER, no compensation:" % d)
    run(["delay_rel_us=8", "rel_adv_us=9"], "THE SAME (8 us) WITH COMPENSATION rel_adv_us=9:")
sys.exit(1 if bad else 0)
