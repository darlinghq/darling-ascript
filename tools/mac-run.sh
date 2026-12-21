#!/bin/sh
# Copyright (C) 2026 Lubos Dolezel
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Runs on the Mac.  Usage: mac-run.sh CASEDIR RESDIR
# Runs every CASEDIR/*.applescript through osascript in both result modes and writes
# RESDIR/<file>.<mode>.{out,err,rc}.  Each run is limited to 20 seconds.
cases=$1
mkdir -p "$2"; res=$(cd "$2" && pwd)
cd "$cases" || exit 1
for f in *.applescript; do
	for mode in h s; do
		if [ $mode = s ]; then flags="-s s"; else flags=""; fi
		perl -e 'alarm 20; exec @ARGV' osascript $flags "$f" \
			> "$res/$f.$mode.out" 2> "$res/$f.$mode.err" < /dev/null
		echo $? > "$res/$f.$mode.rc"
	done
done
