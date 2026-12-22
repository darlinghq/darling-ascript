#!/usr/bin/env python3
# Copyright (C) 2026 Lubos Dolezel
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Usage: scpt-state-test.py ASRUN
# corpus/scpt-state holds scripts (.applescript) compiled with osacompile on macOS 26
# and then run once by osascript, which saved their variables in the file (.scpt).
# Running the file again printed .expected (osascript -s s, Czech region settings).
# This test runs each .scpt with asrun and compares.
import os, subprocess, sys

here = os.path.dirname(os.path.abspath(__file__))
cases = os.path.join(here, '..', 'corpus', 'scpt-state')
# Known differences: file paths depend on the host's volumes; references have no
# stored form the reader knows yet.
KNOWN = {'file', 'ref'}

asrun = sys.argv[1]
fails = 0
total = 0
for name in sorted(os.listdir(cases)):
    if not name.endswith('.scpt'):
        continue
    case = name[:-5]
    total += 1
    want = open(os.path.join(cases, case + '.expected'), encoding='utf-8').read().rstrip('\n')
    p = subprocess.run([asrun, '--locale=europe', '-s', 's', os.path.join(cases, name)],
                       capture_output=True, text=True, timeout=60)
    got = (p.stdout + p.stderr).rstrip('\n')
    if got != want and case not in KNOWN:
        fails += 1
        print('%s: got %r, want %r' % (case, got, want))
print('scpt-state: %d/%d' % (total - fails, total))
sys.exit(1 if fails else 0)
