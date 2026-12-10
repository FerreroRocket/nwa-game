#!/usr/bin/env python3
"""The test runner behind make test, make quick, make golden and make area:
every test group at once, on every core (TEST_JOBS, default all).

  run-tests.py all     the full check (make test): the converter's tests,
                       the unit tests (one process, in their order: some
                       read what earlier ones left), the bench (city, and
                       with the camcorder filter), every replay twice
                       (identical frames) against tests/golden/
  run-tests.py quick   (make quick) the unit tests, and only the replays
                       and the converter's tests that what changed since
                       the last passing quick or all (else since git HEAD)
                       can affect: a level edit, the replays of the areas
                       it's in (tests/areas.txt); a replay or its goldens,
                       that replay; code, every replay
  run-tests.py golden  (make golden) re-records tests/golden/
  run-tests.py area NAME  (make area) one area of tests/areas.txt on a
                       build of its own (--bin DIR: the preview bake): its
                       scripted riders (unit tests), its replays (their
                       screenshots kept), the fly path's frames in it, and
                       its views as PNGs. Nothing compared to the goldens.

Screenshots are compared by CRC-32 (the game's --hash: the PNG it would
write, not written) with the golden files'; PNGs are written only on a
mismatch (build/test/NAME/) or when recording. Times go to
build/test/timings.json (the next run starts the longest first) and the
slowest are printed.
"""
import argparse
import concurrent.futures
import configparser
import hashlib
import importlib.util
import json
import os
import re
import shutil
import subprocess
import sys
import time
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GOLDEN = os.path.join(ROOT, 'tests', 'golden')
EXE = '.exe' if os.name == 'nt' else ''


def rel(p):
    return os.path.relpath(p, ROOT)


# ------------------------------------------------------------- the pool

class Task:
    """One command; ok when it exits 0 (and check(output) agrees)."""

    def __init__(self, name, cmd, env=None, check=None, group=''):
        self.name, self.cmd, self.env, self.check, self.group = name, cmd, env, check, group
        self.ok, self.out, self.secs = None, '', 0.0

    def run(self):
        t = time.perf_counter()
        env = dict(os.environ, **(self.env or {}))
        try:
            r = subprocess.run(self.cmd, cwd=ROOT, env=env, capture_output=True, text=True,
                               errors='replace')
            self.out = r.stdout + r.stderr
            self.ok = r.returncode == 0
        except OSError as e:
            self.out, self.ok = str(e), False
        self.secs = time.perf_counter() - t
        if self.ok and self.check:
            msg = self.check(self)
            if msg:
                self.ok = False
                self.out += msg
        return self


def run_pool(tasks, jobs, timings, quiet=False):
    """Runs tasks, the longest (by timings) first; prints each failure
    with its output as it comes."""
    order = sorted(tasks, key=lambda t: -timings.get(t.name, 1.0))
    failed = []
    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as ex:
        for t in ex.map(Task.run, order):
            if not t.ok:
                failed.append(t)
                sys.stdout.write(f"FAIL    {t.name} ({t.secs:.1f} s)\n{t.out.rstrip()}\n")
            elif not quiet:
                sys.stdout.write(f"ok      {t.name} ({t.secs:.1f} s)\n")
            sys.stdout.flush()
    return failed


def load_timings(path):
    try:
        with open(path) as f:
            return json.load(f)
    except (OSError, ValueError):
        return {}


def save_timings(path, timings, tasks):
    """timings.json: every task's last time (the order of the next run);
    last-run.json: this run's (make profile)."""
    for t in tasks:
        timings[t.name] = round(t.secs, 3)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'w') as f:
        json.dump(timings, f, indent=0, sort_keys=True)
    with open(os.path.join(os.path.dirname(path), 'last-run.json'), 'w') as f:
        json.dump({t.name: round(t.secs, 3) for t in tasks}, f, indent=0, sort_keys=True)


# ------------------------------------------------------------- the areas

def areas():
    cp = configparser.ConfigParser()
    cp.read(os.path.join(ROOT, 'tests', 'areas.txt'))
    out = {}
    for name in cp.sections():
        s = cp[name]
        out[name] = dict(
            level=s.get('level', 'city'),
            rect=[float(v) for v in s.get('rect').split(',')],
            tests=s.get('tests', '').split(), replays=s.get('replays', '').split(),
            views=[v.split('>') for v in s.get('views', '').split()],
            top=float(s.get('top', '0.5')))
    return out


# ------------------------------------------------------------- replays

def replay_specs(spec_text):
    """'ramp:15 carve:30' -> [('ramp', 15), ...] (the Makefile's REPLAYS)."""
    out = []
    for s in spec_text.split():
        n, _, k = s.partition(':')
        out.append((n, int(k or 1)))
    return out


def hashes_of(text):
    return dict(re.findall(r'^(frame_\d+(?:_2x)?\.png) ([0-9a-f]{8})$', text, re.M))


def golden_crcs(name):
    d = os.path.join(GOLDEN, name)
    out = {}
    if os.path.isdir(d):
        for f in sorted(os.listdir(d)):
            if f.endswith('.png'):
                with open(os.path.join(d, f), 'rb') as fh:
                    out[f] = '%08x' % (zlib.crc32(fh.read()) & 0xFFFFFFFF)
    return out


def replay_tasks(game, specs, build):
    """Each replay twice (--hash); after both: same frames, and the goldens'."""
    tasks, checks = [], []
    for name, every in specs:
        cmd = [game, '--replay', f'tests/replays/{name}.txt', '--shot-every', str(every), '--hash']
        a = Task(f'replay {name}', cmd, group='replay')
        b = Task(f'replay {name} (again)', cmd, group='replay')
        tasks += [a, b]
        checks.append((name, every, a, b))

    def after():
        bad = []
        for name, every, a, b in checks:
            if not (a.ok and b.ok):
                continue
            ha, hb = hashes_of(a.out), hashes_of(b.out)
            problems = []
            if not ha:
                problems.append("it took no screenshots")
            if ha != hb:
                problems.append("two runs gave different frames")
            gold = golden_crcs(name)
            if not gold:
                problems.append(f"no goldens in {rel(GOLDEN)}/{name}")
            for f, crc in sorted(gold.items()):
                if ha.get(f) != crc:
                    problems.append(f"differs: {f}" if f in ha else f"not taken: {f}")
            for f in sorted(ha):
                if not f.endswith('_2x.png') and f not in gold:
                    problems.append(f"missing golden for {f}")
            if problems:
                # the PNGs, to look at (only now)
                out = os.path.join(build, name)
                shutil.rmtree(out, ignore_errors=True)
                subprocess.run([game, '--replay', f'tests/replays/{name}.txt', '--shot-every',
                                str(every), '--out', out], cwd=ROOT, capture_output=True)
                shown = problems[:6] + ([f"... {len(problems) - 6} more"] if len(problems) > 6 else [])
                bad.append(f"replay {name}: " + "; ".join(shown) +
                           f"\n        (its frames: {rel(out)}/; vs {rel(GOLDEN)}/{name}/)")
        return bad
    return tasks, after


def record_goldens(game, specs, build, jobs):
    def one(spec):
        name, every = spec
        tmp = os.path.join(build, 'golden', name)
        shutil.rmtree(tmp, ignore_errors=True)
        r = subprocess.run([game, '--replay', f'tests/replays/{name}.txt', '--shot-every',
                            str(every), '--out', tmp], cwd=ROOT, capture_output=True, text=True)
        if r.returncode != 0:
            return f"replay {name} failed:\n{r.stdout}{r.stderr}"
        dst = os.path.join(GOLDEN, name)
        shutil.rmtree(dst, ignore_errors=True)
        os.makedirs(dst)
        shots = sorted(os.listdir(tmp))
        for f in [f for f in shots if f.endswith('.png') and not f.endswith('_2x.png')] + \
                [f for f in shots if f.endswith('_2x.png')][-1:]:
            shutil.copy(os.path.join(tmp, f), dst)
        print(f"GOLDEN  {rel(dst)}")
        return None
    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as ex:
        errs = [e for e in ex.map(one, specs) if e]
    for e in errs:
        print(e)
    return not errs


# ------------------------------------------------------------- quick: what changed

STATE = 'quick-state'
WATCHED = ('game/', 'platform/', 'tests/', 'tools/', 'levels/', 'assets/', 'Makefile')


def watched_files():
    r = subprocess.run(['git', 'ls-files', '-co', '--exclude-standard'], cwd=ROOT,
                       capture_output=True, text=True)
    return sorted(f for f in r.stdout.split('\n')
                  if f and f.startswith(WATCHED) and os.path.isfile(os.path.join(ROOT, f)))


def file_hash(path):
    with open(os.path.join(ROOT, path), 'rb') as f:
        return hashlib.sha1(f.read()).hexdigest()


def changed_since(build):
    """(changed paths, old text of a level by path) since the last passing
    quick or all (build/test/quick-state), or else git HEAD."""
    state_dir = os.path.join(build, STATE)
    files = watched_files()
    try:
        with open(os.path.join(state_dir, 'files.json')) as f:
            old = json.load(f)
    except (OSError, ValueError):
        old = None
    if old is None:
        r = subprocess.run(['git', 'diff', '--name-only', 'HEAD'], cwd=ROOT,
                           capture_output=True, text=True)
        u = subprocess.run(['git', 'ls-files', '-o', '--exclude-standard'], cwd=ROOT,
                           capture_output=True, text=True)
        changed = {f for f in (r.stdout + u.stdout).split('\n') if f.startswith(WATCHED)}

        def old_level(p):
            g = subprocess.run(['git', 'show', f'HEAD:{p}'], cwd=ROOT, capture_output=True,
                               text=True)
            return g.stdout if g.returncode == 0 else ''
        return changed, old_level, 'git HEAD'
    now = {f: file_hash(f) for f in files}
    changed = {f for f in set(now) | set(old) if now.get(f) != old.get(f)}

    def old_level(p):
        try:
            with open(os.path.join(state_dir, p)) as f:
                return f.read()
        except OSError:
            return ''
    return changed, old_level, 'the last passing run'


def save_state(build):
    state_dir = os.path.join(build, STATE)
    shutil.rmtree(state_dir, ignore_errors=True)
    os.makedirs(os.path.join(state_dir, 'levels'))
    files = watched_files()
    with open(os.path.join(state_dir, 'files.json'), 'w') as f:
        json.dump({p: file_hash(p) for p in files}, f, indent=0)
    for p in files:
        if p.startswith('levels/') and p.endswith('.lvl'):
            shutil.copy(os.path.join(ROOT, p), os.path.join(state_dir, p))


def gen_level():
    spec = importlib.util.spec_from_file_location('gen_level', os.path.join(ROOT, 'tools', 'gen-level.py'))
    gl = importlib.util.module_from_spec(spec)
    sys.modules['gen_level'] = gl
    spec.loader.exec_module(gl)
    return gl


POINT_KEYS = ('at', 'eye', 'look', 'from', 'to', 'a', 'b', 'target', 'center', 'pos')
AREA_MARGIN = 10.0  # m: an item's point this far outside an area still counts


def item_places(it):
    """An item's points (x, z) and rects in plan, from its keys."""
    pts, rects = [], []
    for k, v in it.kv.items():
        try:
            nums = [float(x) for x in v.split(',')]
        except ValueError:
            continue
        if k == 'rect' and len(nums) == 4:
            rects.append(nums)
        elif k == 'path' and len(nums) >= 2 and len(nums) % 2 == 0:
            pts += [(nums[i], nums[i + 1]) for i in range(0, len(nums), 2)]
        elif k in POINT_KEYS and len(nums) == 3:
            pts.append((nums[0], nums[2]))
        elif k in POINT_KEYS and len(nums) == 2:
            pts.append((nums[0], nums[1]))
    return pts, rects


def level_areas(gl, path, old_text, all_areas):
    """The areas an edit to a level touches: each item added or removed
    (or changed: both), by its places; an item with no place, every area
    of the level."""
    new_text = open(os.path.join(ROOT, path)).read()

    def items(text):
        out = {}
        try:
            for it in gl.parse(text):
                key = (it.kind, tuple(sorted(it.kv.items())))
                out[key] = out.get(key, []) + [it]
        except Exception:  # (a parse error: the bake will say; everything)
            return None
        return out
    a, b = items(old_text), items(new_text)
    name = None
    for it in gl.parse(new_text) if b is not None else ():
        if it.kind == 'level':
            name = it.kv.get('name')
            break
    mine = {n for n, ar in all_areas.items() if ar['level'] == name}
    if a is None or b is None:
        return mine
    hit = set()
    for key in set(a) | set(b):
        na, nb = a.get(key, []), b.get(key, [])
        if len(na) == len(nb):
            continue
        it = (na or nb)[0]
        pts, rects = item_places(it)
        if not pts and not rects:
            return mine  # (a level line, a sweep's leg: anywhere)
        m = AREA_MARGIN
        got = set()
        for n in mine:
            x0, z0, x1, z1 = all_areas[n]['rect']
            if any(x0 - m <= x <= x1 + m and z0 - m <= z <= z1 + m for x, z in pts) or \
                    any(r[0] <= x1 + m and x0 - m <= r[2] and r[1] <= z1 + m and z0 - m <= r[3]
                        for r in rects):
                got.add(n)
        hit |= got or mine
    return hit


CONVERTER = ('tools/gen-level.py', 'tools/test_gen_level.py', 'tools/pvs.c',
             'tools/gen-decals.py', 'tools/gen-textures.py', 'game/tuning.h',
             'game/tricks.h', 'game/meshes.h')
GENERATED_BY_LEVELS = ('game/level_data.c',)
NOT_CODE = ('tests/areas.txt', 'tools/run-tests.py', 'tools/montage.py', 'tests/charsheet.c')


def quick_selection(build, specs, all_areas):
    changed, old_level, since = changed_since(build)
    names = {n for n, _ in specs}
    replays, converter, everything, why = set(), False, False, []
    gl = None
    for p in sorted(changed):
        if p in CONVERTER:
            converter = True
        if p.startswith('levels/') and p.endswith('.lvl'):
            gl = gl or gen_level()
            hit = level_areas(gl, p, old_level(p), all_areas)
            why.append(f"{p}: {' '.join(sorted(hit)) or 'no area'}")
            for a in hit:
                replays |= set(all_areas[a]['replays'])
        elif p.startswith('tests/replays/') and p.endswith('.txt'):
            replays.add(os.path.basename(p)[:-4])
            why.append(p)
        elif p.startswith('tests/golden/'):
            replays.add(p.split('/')[2])
            why.append(p)
        elif p in GENERATED_BY_LEVELS or p in NOT_CODE or p.endswith(('.md', '.png', '.txt')) \
                and not p.startswith(('game/', 'platform/')):
            continue
        elif p.startswith(('game/', 'platform/', 'tests/', 'tools/', 'assets/')) or p == 'Makefile':
            everything = True
            why.append(p)
    if everything:
        replays = set(names)
    tagged = {r for a in all_areas.values() for r in a['replays']}
    if changed and not everything:
        replays |= names - tagged  # (replays in no area: whenever anything changes)
    return [s for s in specs if s[0] in replays], converter, since, why, changed


# ------------------------------------------------------------- area

def ppm_to_png(src, dst, scale=1):
    data = open(src, 'rb').read()
    m = re.match(rb'P6\s+(\d+)\s+(\d+)\s+(\d+)\s', data)
    w, h = int(m.group(1)), int(m.group(2))
    px = data[m.end():]
    rows = []
    for j in range(h):
        row = px[j * w * 3:(j + 1) * w * 3]
        if scale > 1:
            row = b''.join(row[i:i + 3] * scale for i in range(0, len(row), 3))
        rows += [row] * scale
    raw = b''.join(b'\0' + r for r in rows)

    def chunk(t, d):
        return len(d).to_bytes(4, 'big') + t + d + (zlib.crc32(t + d) & 0xFFFFFFFF).to_bytes(4, 'big')
    with open(dst, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', (w * scale).to_bytes(4, 'big') +
                (h * scale).to_bytes(4, 'big') + bytes([8, 2, 0, 0, 0])) +
                chunk(b'IDAT', zlib.compress(raw, 6)) + chunk(b'IEND', b''))


# ------------------------------------------------------------- main

def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('mode', choices=('all', 'quick', 'golden', 'area', 'topdown'))
    ap.add_argument('area', nargs='?')
    ap.add_argument('--bin', default='build', help="the build dir (BUILD)")
    ap.add_argument('--replays', default='', help="NAME:N ... (the Makefile's REPLAYS)")
    ap.add_argument('--jobs', type=int, default=int(os.environ.get('TEST_JOBS') or 0) or os.cpu_count())
    ap.add_argument('--env', action='append', default=[], help="K=V for the converter's tests")
    a = ap.parse_args()
    B = a.bin
    game = os.path.join(B, 'desktop', 'game' + EXE)
    run_tests = os.path.join(B, 'test', 'run_tests' + EXE)
    bench = os.path.join(B, 'test', 'bench' + EXE)
    test_dir = os.path.join(B, 'test')
    timings_path = os.path.join(test_dir, 'timings.json')
    timings = load_timings(timings_path)
    specs = replay_specs(a.replays)
    all_areas = areas()
    conv_env = dict(kv.split('=', 1) for kv in a.env)
    t0 = time.perf_counter()

    if a.mode == 'topdown':  # (the Makefile's BAKE_TOPDOWN for an area)
        ar = all_areas.get(a.area)
        if ar is None:
            return 2
        print(f"{ar['level']}:{','.join(repr(v) for v in ar['rect'])}:{ar['top']!r}:"
              f"{os.path.join(B, 'out', 'top.png')}")
        return 0
    if a.mode == 'golden':
        return 0 if record_goldens(game, specs, test_dir, a.jobs) else 1

    tasks, after = [], (lambda: [])
    if a.mode == 'all':
        tasks.append(Task('converter tests', [sys.executable, 'tools/test_gen_level.py', '-q'],
                          env=conv_env))
        tasks.append(Task('unit tests', [run_tests]))
        tasks.append(Task('bench city', [bench, 'city']))
        tasks.append(Task('bench city --camcorder', [bench, 'city', '--camcorder']))
        rt, after = replay_tasks(game, specs, test_dir)
        tasks += rt
    elif a.mode == 'quick':
        sel, converter, since, why, changed = quick_selection(test_dir, specs, all_areas)
        print(f"QUICK   {len(changed)} file(s) changed since {since}" +
              (": " + "; ".join(why[:8]) + (" ..." if len(why) > 8 else "") if why else ""))
        print(f"QUICK   replays: {' '.join(n for n, _ in sel) or 'none'}"
              f"{'; the converter tests' if converter else ''}")
        tasks.append(Task('unit tests', [run_tests]))
        if converter:
            tasks.append(Task('converter tests', [sys.executable, 'tools/test_gen_level.py', '-q'],
                              env=conv_env))
        rt, after = replay_tasks(game, sel, test_dir)
        tasks += rt
    elif a.mode == 'area':
        if a.area not in all_areas:
            print(f"no area {a.area!r} in tests/areas.txt: {' '.join(all_areas)}")
            return 2
        ar = all_areas[a.area]
        out = os.path.join(B, 'out')
        os.makedirs(out, exist_ok=True)
        for f in os.listdir(out):  # (top.png is the bake's, just made)
            if f != 'top.png':
                p = os.path.join(out, f)
                shutil.rmtree(p) if os.path.isdir(p) else os.remove(p)
        rect = ','.join(repr(v) for v in ar['rect'])
        if ar['tests']:
            tasks.append(Task(f"riders: {' '.join(ar['tests'])}",
                              [run_tests] + ['=' + t for t in ar['tests']]))
        every = dict(specs)
        for r in ar['replays']:
            tasks.append(Task(f'replay {r}', [game, '--replay', f'tests/replays/{r}.txt',
                                              '--shot-every', str(max(every.get(r, 30), 30)),
                                              '--out', os.path.join(out, 'replay_' + r)]))
        fly = Task(f"fly-through in {a.area}", [bench, ar['level'], '--area', rect])
        fly.check = None
        tasks.append(fly)
        for k, (eye, look) in enumerate(ar['views']):
            ppm = os.path.join(out, f'view{k + 1}.ppm')
            tasks.append(Task(f'view {k + 1} ({eye} > {look})',
                              [bench, ar['level'], '--shot', eye, look, ppm]))
    tasks_all = list(tasks)
    failed = run_pool(tasks, a.jobs, timings)
    msgs = after()
    for m in msgs:
        print("FAIL    " + m)
    save_timings(timings_path, timings, tasks_all)

    if a.mode == 'area':
        out = os.path.join(B, 'out')
        for f in sorted(os.listdir(out)):
            if f.endswith('.ppm'):
                ppm_to_png(os.path.join(out, f), os.path.join(out, f[:-4] + '.png'), 2)
                os.remove(os.path.join(out, f))
        fly = next(t for t in tasks_all if t.name.startswith('fly-through'))
        # (the preview has no visibility sets: its frame times are an upper bound)
        lines = [l for l in fly.out.split('\n') if 'frames along' in l or 'estimated N0120' in l
                 or 'queue' in l.lower()][:4]
        print("AREA    " + a.area + ": " + "\n        ".join(lines))
        failed = [t for t in failed if not t.name.startswith('fly-through')]
        if fly.ok is False:
            print("        (over the bench's limits; the preview draws every chunk: "
                  "make bench for the real figure)")
        print(f"AREA    pictures in {rel(out)}/: top.png (from above), view*.png, replay_*/")

    slow = sorted(tasks_all, key=lambda t: -t.secs)[:5]
    print("TIME    %.1f s on %d jobs; slowest: %s" % (
        time.perf_counter() - t0, a.jobs, ", ".join(f"{t.name} {t.secs:.1f} s" for t in slow)))
    if failed or msgs:
        if msgs:
            print("        if a change to the picture is intended: make golden (and look)")
        return 1
    if a.mode in ('all', 'quick'):
        save_state(test_dir)
    print("TEST    ok")
    return 0


if __name__ == '__main__':
    sys.exit(main())
