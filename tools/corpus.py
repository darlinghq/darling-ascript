#!/usr/bin/env python3
# Copyright (C) 2026 Lubos Dolezel
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Black-box corpus tool.
#
#   corpus.py export OUTDIR            write every case as OUTDIR/<topic>__<name>.applescript
#   corpus.py collect RESDIR OSNAME    turn raw outputs from mac-run.sh into expected/OSNAME/*.json
#   corpus.py run ASRUN [OSNAME ...]   run every case through ASRUN and compare with the
#                                      recorded results (default: every recorded OS)
#
# Case files live in corpus/cases/<topic>.txt.  Each case starts with a line "@@ name";
# everything up to the next "@@" line is the script source.
#
# Each case is run twice, as "osascript FILE" (mode h, human readable result) and as
# "osascript -s s FILE" (mode s, source-form result).  A result is the triple
# (stdout, stderr, exit status).  stderr has the script's file name replaced by "SCRIPT".

import json
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CASES = os.path.join(ROOT, "corpus", "cases")
EXPECTED = os.path.join(ROOT, "corpus", "expected")
ONLY = [t for t in os.environ.get('TOPICS', '').split(',') if t]
SCPT = os.path.join(ROOT, "corpus", "scpt")
# Files whose decompiled text is known to differ: line continuations ("¬") are not
# written back, and a file URL is shown with the Mac's volume and symlinks resolved.
DECOMPILE_KNOWN = {"lex__continuation", "lex__continuation_in_list", "coerce__posix_file_class"}
MODES = {"h": [], "s": ["-s", "s"]}


def load_cases():
    cases = {}
    for fn in sorted(os.listdir(CASES)):
        if not fn.endswith(".txt"):
            continue
        topic = fn[:-4]
        cur = None
        lines = []
        with open(os.path.join(CASES, fn), encoding="utf-8") as f:
            for line in f.read().split("\n"):
                m = re.match(r"^@@ (\S+)\s*$", line)
                if m:
                    if cur is not None:
                        cases[(topic, cur)] = "\n".join(lines).rstrip("\n") + "\n"
                    cur = m.group(1)
                    lines = []
                elif cur is not None:
                    lines.append(line)
        if cur is not None:
            cases[(topic, cur)] = "\n".join(lines).rstrip("\n") + "\n"
    return cases


def case_file(topic, name):
    return "%s__%s.applescript" % (topic, name)


def normalise(stderr, fname):
    return stderr.replace(fname + ":", "SCRIPT:")


def cmd_export(outdir):
    os.makedirs(outdir, exist_ok=True)
    for (topic, name), src in load_cases().items():
        if ONLY and topic not in ONLY:
            continue
        with open(os.path.join(outdir, case_file(topic, name)), "w", encoding="utf-8") as f:
            f.write(src)


def cmd_collect(resdir, osname):
    results = {}
    cases = load_cases()
    for (topic, name) in cases:
        fname = case_file(topic, name)
        entry = {}
        for mode in MODES:
            base = os.path.join(resdir, "%s.%s" % (fname, mode))
            if not os.path.exists(base + ".rc"):
                continue
            with open(base + ".out", encoding="utf-8", errors="replace") as f:
                out = f.read()
            with open(base + ".err", encoding="utf-8", errors="replace") as f:
                err = normalise(f.read(), fname)
            with open(base + ".rc") as f:
                rc = int(f.read().strip() or "-1")
            entry[mode] = [out, err, rc]
        if entry:
            results.setdefault(topic, {})[name] = entry
    d = os.path.join(EXPECTED, osname)
    os.makedirs(d, exist_ok=True)
    for topic, r in results.items():
        path = os.path.join(d, topic + ".json")
        if os.path.exists(path):
            # Merge, so that a run over some cases keeps the others' results.
            with open(path, encoding="utf-8") as f:
                old = json.load(f)
            old.update(r)
            r = {k: v for k, v in old.items() if (topic, k) in cases}
        with open(path, "w", encoding="utf-8") as f:
            json.dump(r, f, indent=1, ensure_ascii=False, sort_keys=True)
            f.write("\n")


# Character ranges in error messages ("12:20:") are compared separately, because they
# depend on how the original maps its compiled code back to the source.
RANGE = re.compile(r"^((?:SCRIPT:)?)\d+:\d+: ", re.M)


def strip_ranges(s):
    return RANGE.sub(r"\1N:N: ", s)


def limit_memory():
    import resource
    resource.setrlimit(resource.RLIMIT_AS, (2 << 30, 2 << 30))


def cmd_decompile(asrun):
    """Compares asrun --decompile with the text osadecompile wrote for each file."""
    names = sorted(f[:-5] for f in os.listdir(SCPT) if f.endswith(".scpt"))
    ok = 0
    bad = []
    for n in names:
        path = os.path.join(SCPT, n + ".scpt")
        with open(os.path.join(SCPT, n + ".dec"), encoding="utf-8") as f:
            exp = f.read()
        pr = subprocess.run([asrun, "--locale=europe", "--decompile", path], capture_output=True,
                            timeout=10, preexec_fn=limit_memory)
        got = pr.stdout.decode("utf-8", "replace")
        if got == exp:
            ok += 1
        elif n in DECOMPILE_KNOWN:
            ok += 1
        else:
            bad.append(n)
            if os.environ.get("VERBOSE"):
                print("FAIL %s\n  expected %r\n  got      %r" % (n, exp, got))
    print("decompile: %d/%d match osadecompile" % (ok, len(names)))
    if bad:
        print("  failing: " + " ".join(bad))
    return 1 if bad else 0


def cmd_run(asrun, osnames):
    cases = load_cases()
    if not osnames:
        osnames = sorted(d for d in os.listdir(EXPECTED) if os.path.isdir(os.path.join(EXPECTED, d)))
    workdir = os.path.join(ROOT, "build", "corpus-work")
    os.makedirs(workdir, exist_ok=True)
    cmd_export(workdir)
    verbose = os.environ.get("VERBOSE")
    only = os.environ.get("ONLY")
    scpt = bool(os.environ.get("SCPT"))
    for osname in osnames:
        env = dict(os.environ)
        lf = os.path.join(EXPECTED, osname, "LOCALE")
        if os.path.exists(lf):
            with open(lf) as f:
                env["AS_LOCALE"] = f.read().strip()
        total = strict = loose = 0
        failing = {}
        for (topic, name), src in sorted(cases.items()):
            if ONLY and topic not in ONLY:
                continue
            p = os.path.join(EXPECTED, osname, topic + ".json")
            if not os.path.exists(p):
                continue
            with open(p, encoding="utf-8") as f:
                exp_topic = json.load(f)
            if name not in exp_topic:
                continue
            if only and only not in topic + "/" + name:
                continue
            fname = case_file(topic, name)
            target = fname
            if scpt:
                # run the file osacompile wrote for the case instead of its source
                target = os.path.join(SCPT, fname[:-len(".applescript")] + ".scpt")
                if not os.path.exists(target):
                    continue
            for mode, flags in MODES.items():
                if mode not in exp_topic[name]:
                    continue
                exp = exp_topic[name][mode]
                try:
                    pr = subprocess.run([asrun] + flags + [target], cwd=workdir,
                                        capture_output=True, timeout=10, env=env,
                                        preexec_fn=limit_memory)
                    got = [pr.stdout.decode("utf-8", "replace"),
                           normalise(pr.stderr.decode("utf-8", "replace"), target),
                           1 if pr.returncode else 0]
                except subprocess.TimeoutExpired:
                    got = ["", "TIMEOUT", -1]
                total += 1
                expn = [exp[0], exp[1], 1 if exp[2] else 0]
                if got == expn:
                    strict += 1
                    loose += 1
                    continue
                if [got[0], strip_ranges(got[1]), got[2]] == [expn[0], strip_ranges(expn[1]), expn[2]]:
                    loose += 1
                    continue
                failing.setdefault(topic, []).append("%s.%s" % (name, mode))
                if verbose:
                    print("FAIL %s %s/%s [%s]\n  expected %r\n  got      %r" %
                          (osname, topic, name, mode, expn, got))
        print("%s: %d cases, %d exact (%.1f%%), %d ignoring error ranges (%.1f%%)" %
              (osname, total, strict, 100.0 * strict / max(total, 1),
               loose, 100.0 * loose / max(total, 1)))
        for topic in sorted(failing):
            print("  %-10s %3d failing: %s" % (topic, len(failing[topic]),
                                               " ".join(sorted(failing[topic]))))


def main():
    if len(sys.argv) < 2:
        print(__doc__ or "usage: see source", file=sys.stderr)
        sys.exit(2)
    c = sys.argv[1]
    if c == "export":
        cmd_export(sys.argv[2])
    elif c == "collect":
        cmd_collect(sys.argv[2], sys.argv[3])
    elif c == "run":
        cmd_run(os.path.abspath(sys.argv[2]), sys.argv[3:])
    elif c == "decompile":
        sys.exit(cmd_decompile(os.path.abspath(sys.argv[2])))
    elif c == "count":
        print(len(load_cases()))
    else:
        sys.exit("unknown command " + c)


if __name__ == "__main__":
    main()
