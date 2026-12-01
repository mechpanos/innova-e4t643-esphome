#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""tx_timeline.py - what the line looked like while the ESP32 was sending tails (milestone 3).

    python3 tools/tx_timeline.py captures/2026-12-01_tx_keys.log.gz           # one line per key press
    python3 tools/tx_timeline.py captures/2026-12-01_tx_keys.log.gz --runs    # also every run of identical frames
    python3 tools/tx_timeline.py captures/2026-12-01_thermostat_1.log.gz      # setpoint steps: without and with an idle tail
    python3 tools/tx_timeline.py captures/2026-11-25_keys_part2.log.gz        # the same, for the real display

For every frame: the pre-pulse, the 56 bits, what kind of tail follows, and WHERE the tail sits, in microseconds from
the start of the data (D = one tick after the rising edge that ends the sync):
    fall = the falling edge of the long low before the start pulse,  rise = the rising edge of the start pulse.
A key press is a run of frames with the same key tail. For each one it prints how many frames it lasted, where the
tail sat, what tail the frame before it carried, and what the board's own 56 bits did: the frame of the press in which
the display switched to the setpoint, the setpoint changed, or the fan speed changed - or NO REACTION.
"""
import sys, os, json, collections, statistics
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import fcwave
T = fcwave.TICK
K = json.load(open(os.path.join(HERE, "key_tails.json"), encoding="utf-8"))
NAMES = {v["shape"]: k for k, v in K.items()}
SPEED = {"0111": "auto", "1011": "night", "1101": "low", "1110": "high"}
hh = lambda t: "%02d:%02d:%05.2f" % (t // 3600, (t // 60) % 60, t % 60)

def frames(path):
    out = []
    for t, b in fcwave.load_bursts(path, with_time=True):
        p = fcwave.parse(b)
        if not p: continue
        pre, bits, tail = p
        start = 2 if pre else 0
        e = [0.0]
        for v in b: e.append(e[-1] + abs(v))
        D = e[start + 7] + T
        fall = rise = None
        for k in range(start + 8, len(b)):
            if b[k] < 0 and (e[k + 1] - D) / T > 60 and abs(b[k]) / T >= 3.5:
                fall, rise = e[k] - D, e[k + 1] - D; break
        if not tail: kind = "none"
        else:
            tk = fcwave.tailkey(tail)
            kind = "idle" if tk == fcwave.IDLE_TAIL else NAMES.get(tk, "other")
            # an idle tail followed by a few microseconds high and a short low: the board's own short pulse (PROTOCOL section 13)
            if kind == "other" and tk.startswith(fcwave.IDLE_TAIL + " "): kind, glitch = "idle", True
        out.append(dict(t=t, pre=pre, bits=bits, kind=kind, fall=fall, rise=rise, glitch=bool(tail) and kind == "idle" and tk != fcwave.IDLE_TAIL))
    return out

args = [a for a in sys.argv[1:] if not a.startswith("--")]
if not args: sys.exit(__doc__)
for path in args:
    F = frames(path)
    print("%s: %d frames, %s - %s" % (os.path.basename(path), len(F), hh(F[0]["t"]), hh(F[-1]["t"])))
    print("  tails:", dict(collections.Counter(f["kind"] for f in F)), " pre-pulse:", dict(collections.Counter(f["pre"] for f in F)))
    g = sum(1 for f in F if f["glitch"])
    if g: print("  idle tails followed by a short extra low pulse: %d" % g)
    if "--runs" in sys.argv:
        runs = []
        for f in F:
            if f["kind"] == "other": continue
            key = (f["kind"], "0" if f["pre"] == 0 else "2/3", SPEED.get(f["bits"][24:28], "?"), "setpoint" if f["bits"][36] == "1" else "room")
            if runs and runs[-1][0] == key: runs[-1][2] += 1
            else: runs.append([key, f["t"], 1])
        for key, t, n in runs:
            if n >= 3 or key[0] not in ("none", "idle"):
                print("  %s x%-5d tail=%-16s pre-pulse=%-3s fan=%-5s display shows %s" % (hh(t), n, key[0], key[1], key[2], key[3]))
    print("  KEY PRESSES (what the board's own 56 bits did, counted in frames of the press):")
    def state(bits):
        return ("setpoint %s" % fcwave.number(bits)[:2] if bits[36] == "1" else "room", SPEED.get(bits[24:28], bits[24:28]))
    i = 0
    while i < len(F):
        if F[i]["kind"] in ("none", "idle", "other"): i += 1; continue
        j = i
        while j < len(F) and F[j]["kind"] == F[i]["kind"]: j += 1
        prev = state(F[i - 1]["bits"]) if i else state(F[i]["bits"])
        start = prev; ch = []
        for k in range(i, min(j + 8, len(F))):
            cur = state(F[k]["bits"])
            if cur != prev:
                what = []
                if cur[0] != prev[0]: what.append(cur[0])
                if cur[1] != prev[1]: what.append("fan " + cur[1])
                ch.append("frame %d%s: %s" % (k - i + 1, " (after release)" if k >= j else "", ", ".join(what)))
                prev = cur
        fall = [f["fall"] for f in F[i:j] if f["fall"]]; rise = [f["rise"] for f in F[i:j] if f["rise"]]
        around = F[i - 1]["kind"] if i else "?"
        print("    %s %-16s %3d frames, tail at D+%.0f / D+%.0f us, tail before it: %-4s | display showed %s, fan %s | %s" % (
            hh(F[i]["t"]), F[i]["kind"], j - i, statistics.median(fall) if fall else 0, statistics.median(rise) if rise else 0, around,
            start[0], start[1], "; ".join(ch) if ch else "NO REACTION"))
        i = j
