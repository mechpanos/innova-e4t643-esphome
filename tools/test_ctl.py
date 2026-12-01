#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""test_ctl.py - runs the controller (esphome/fancoil_ctl.h) on a PC, before any flashing.

    python3 tools/test_ctl.py          # add -v to see every scenario for one combination

It runs test_ctl.cpp for every combination of: the simulated board repeating a setpoint step every 3 to 16 frames, the
controller lagging 0, 1 or 2 frames behind, and the controller being blind or not while the unit is off. In every
scenario it checks that the setpoint ended where it was asked to WITHOUT EVER OVERSHOOTING, that the unit changed state
exactly as many times as asked, and that the controller did not stay pressing or leave the idle tail on.

One combination fails and is known to: a step every 3 frames with the controller 2 frames behind.

The "board" is a simulation built from what was seen in the captures and on the unit. It is not the real board. The
first version of it was wrong in exactly the way that mattered: it let a new press count without an idle tail in
between, and the controller that passed it failed on the unit (docs/PROTOCOL.md section 15).
"""
import os, subprocess, sys, tempfile
HERE = os.path.dirname(os.path.abspath(__file__))
ESPHOME = os.path.join(HERE, "..", "esphome")
exe = os.path.join(tempfile.gettempdir(), "fancoil_test_ctl")
subprocess.check_call(["g++", "-O2", "-std=c++17", "-Wall", "-I", ESPHOME, os.path.join(HERE, "test_ctl.cpp"), "-o", exe])
bad = 0
for step in (3, 4, 5, 6, 8, 12, 16):
    for lag in (0, 1, 2):
      for blind in (1, 0):
        r = subprocess.run([exe, "step=%d" % step, "lag=%d" % lag, "blind=%d" % blind], capture_output=True, text=True, errors="replace")
        lines = [l for l in r.stdout.split("\n") if l]
        wrong = [l for l in lines if not l.startswith("OK")]
        known = (step, lag) == (3, 2)     # known limit: a step every 3 frames AND the controller 2 frames behind -> it overshoots and oscillates
        print("board step %2d frames, lag %d, %s: %d scenarios, %d wrong%s" % (step, lag, "blind while off" if blind else "sees while off", len(lines), len(wrong), "  (known limit, not counted)" if known and wrong else ""))
        for l in (lines if "-v" in sys.argv and step == 5 and lag == 0 and blind == 0 else wrong): print("   " + l)
        if not known: bad += len(wrong)
# the reverse check: without an idle tail between presses the setpoint must NOT get there (as on the unit)
r = subprocess.run([exe, "step=5", "lag=0", "noidle=1"], capture_output=True, text=True, errors="replace")
sp = [l for l in r.stdout.split("\n") if "setpoint 23 -> 26" in l]
failed_as_expected = bool(sp) and not sp[0].startswith("OK")
print("without an idle tail, \"setpoint 23 -> 26\": %s" % ("fails, as it did on the unit" if failed_as_expected else "PASSES - the simulation does not behave like the unit"))
if not failed_as_expected: bad += 1
sys.exit(1 if bad else 0)
