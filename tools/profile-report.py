#!/usr/bin/env python3
"""make profile's report: the slowest steps of the make all just run.

usage: profile-report.py BUILD

Reads BUILD/profile.log (each recipe line's milliseconds, tools/time-
shell.sh), BUILD/bake-times.log (the bake's stages, gen-level.py
BAKE_TIMES) and BUILD/test/last-run.json (each test task, run-tests.py).
The bake's and the tests' own recipe lines are shown by their parts.
Times are wall clock; with -j many overlap, so they add up to more than
the run took."""
import json
import os
import re
import sys


def short(cmd):
    """A recipe line, named by what it makes."""
    if "'-xlto'" in cmd:
        return "LTO partition (device link)"
    toks = cmd.split()
    out = toks[toks.index('-o') + 1] if '-o' in toks[:-1] else None
    gcc = toks and toks[0].endswith('gcc')
    if gcc and '-c' in toks:
        srcs = [t for t in toks if t.endswith(('.c', '.S'))]
        where = 'device' if 'arm-none-eabi' in toks[0] else 'host'
        return f"compile {srcs[0] if srcs else out} ({where})"
    if gcc and out:
        return f"link {out}"
    m = re.search(r'nwlink@\S+ (\S+)', cmd)
    if m:
        return f"nwlink {m.group(1)}" + (f" -> {out}" if out else '')
    return cmd[:90]


def main():
    build = sys.argv[1] if len(sys.argv) > 1 else 'build'
    steps = []
    try:
        with open(os.path.join(build, 'profile.log')) as f:
            for line in f:
                ms, _, cmd = line.rstrip('\n').partition('\t')
                if cmd.startswith(('echo ', 'mkdir ', '@')) or 'run-tests.py' in cmd \
                        or 'gen-level.py' in cmd and 'BAKE_PREVIEW' not in cmd:
                    continue  # (the bake's and the tests' parts are below)
                steps.append((int(ms) / 1000.0, short(cmd)))
    except OSError:
        print(f"no {build}/profile.log: run make profile")
        return 1
    try:
        with open(os.path.join(build, 'bake-times.log')) as f:
            for line in f:
                m = re.match(r'gen-level: time +([0-9.]+) s  (.*)', line)
                if m and 'emit (all of it)' not in m.group(2):
                    steps.append((float(m.group(1)), 'bake: ' + m.group(2)))
                elif m:
                    steps.append((float(m.group(1)), 'bake (all of ' + m.group(2).split(':')[0] + ')'))
    except OSError:
        pass  # (nothing baked: the level was up to date)
    try:
        with open(os.path.join(build, 'test', 'last-run.json')) as f:
            for k, v in json.load(f).items():
                steps.append((float(v), 'test: ' + k))
    except (OSError, ValueError):
        pass
    steps.sort(key=lambda s: -s[0])
    print("PROFILE the slowest steps (wall clock; with -j they overlap):")
    for secs, what in steps[:10]:
        print(f"  {secs:8.1f} s  {what}")
    return 0


if __name__ == '__main__':
    sys.exit(main())
