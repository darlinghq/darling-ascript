#!/bin/sh
# Copyright (C) 2026 Lubos Dolezel
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Usage: mac-batch.sh USER@HOST OSNAME
# Copies the corpus to a fresh temporary directory on the Mac, runs it through osascript
# there, removes the directory again and records the results in corpus/expected/OSNAME.
# Claim the Mac first (see README).
set -e
host=$1
osname=$2
here=$(cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
python3 "$here/tools/corpus.py" export "$work/cases"
cp "$here/tools/mac-run.sh" "$work/"
tar -C "$work" -czf "$work/in.tgz" cases mac-run.sh
ssh "$host" 'D=$(mktemp -d) && cd "$D" && tar -xzf - && sh mac-run.sh cases res >/dev/null 2>&1; tar -czf - res; cd / && rm -rf "$D"' \
	< "$work/in.tgz" > "$work/out.tgz"
tar -C "$work" -xzf "$work/out.tgz"
python3 "$here/tools/corpus.py" collect "$work/res" "$osname"
