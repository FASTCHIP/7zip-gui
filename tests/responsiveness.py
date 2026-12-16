"""Measure GUI responsiveness of long operations on one fixed data set.

Runs the test-only `responsiveness` binary against fixtures built once in --dir,
samples the output folder from outside the process (temporary space), and writes
a JSON report. Use --compare to see before/after medians on the same stand.

usage: responsiveness.py --engine <7zz> --harness <responsiveness> --dir <folder>
                         [--repeats 2] [--out report.json] [--compare before.json]
"""
from pathlib import Path
import argparse, hashlib, json, os, shutil, statistics, subprocess as sp, sys, tempfile, time, zipfile

ap = argparse.ArgumentParser()
ap.add_argument('--engine', required=True)
ap.add_argument('--harness', required=True)
ap.add_argument('--dir', required=True)
ap.add_argument('--repeats', type=int, default=2)
ap.add_argument('--out', default='')
ap.add_argument('--compare', default='')
ap.add_argument('--limit', type=int, default=600)
ap.add_argument('--only', default='')
a = ap.parse_args()

harness = Path(a.harness).resolve()
root = Path(a.dir).resolve()
root.mkdir(parents=True, exist_ok=True)

VERSION = 4
# Stay under the app's own extraction limits (50000 entries, 16 GiB) so the job runs.
MANY = (45000, 64 << 10)        # 45000 flat members of 64 KiB: many files, 2.7 GiB
MANIFEST = root / 'fixture.json'


def tree_bytes(folder):
    total = 0
    for base, _dirs, files in os.walk(folder):
        for name in files:
            try:
                total += os.lstat(os.path.join(base, name)).st_size
            except FileNotFoundError:
                pass
    return total


def build_fixtures():
    stamp = {'version': VERSION, 'many': list(MANY)}
    if MANIFEST.exists():
        try:
            if json.loads(MANIFEST.read_text()) == stamp:
                return stamp
        except ValueError:
            pass
    for entry in root.iterdir():
        if entry.name == MANIFEST.name:
            continue
        shutil.rmtree(entry) if entry.is_dir() else entry.unlink()
    many = root / 'many.zip'
    with zipfile.ZipFile(many, 'w', zipfile.ZIP_DEFLATED, compresslevel=1) as z:
        for i in range(MANY[0]):
            z.writestr('file-%05d.bin' % i, os.urandom(MANY[1]))
    MANIFEST.write_text(json.dumps(stamp))
    return stamp


def clean_outputs(keep):
    # The report we compare against may live inside this folder; never delete it.
    protected = set(keep) | {MANIFEST.name}
    for extra in (a.compare, a.out):
        if extra:
            path = Path(extra)
            if path.resolve().parent == root:
                protected.add(path.name)
    for entry in root.iterdir():
        if entry.name in protected:
            continue
        shutil.rmtree(entry) if entry.is_dir() else entry.unlink()


def verify_bytes(archive, folder, sample=20):
    """Independently decompress sampled members and compare SHA-256 with the output."""
    checked = mismatched = 0
    with zipfile.ZipFile(archive) as z:
        names = [n for n in z.namelist() if not n.endswith('/')]
        step = max(1, len(names) // sample)
        for name in names[::step][:sample]:
            out = Path(folder) / name
            if not out.is_file():
                mismatched += 1
                continue
            want = hashlib.sha256(z.read(name)).hexdigest()
            got = hashlib.sha256(out.read_bytes()).hexdigest()
            checked += 1
            if want != got:
                mismatched += 1
    return {'sampled': checked, 'mismatched': mismatched}


def run(scenario, name, cancel_after):
    keep = {'many.zip'}
    if scenario == 'extract':
        clean_outputs(keep)
    baseline = tree_bytes(root)
    home = tempfile.mkdtemp(prefix='resp-', dir=str(root))
    env = dict(os.environ)
    env.update(QT_QPA_PLATFORM='offscreen', LC_ALL='C.UTF-8', SEZ7_LANG='ru',
               HOME=home, XDG_CONFIG_HOME=home, XDG_RUNTIME_DIR=home, TMPDIR=home)
    for key in ('WAYLAND_DISPLAY', 'DISPLAY', 'DBUS_SESSION_BUS_ADDRESS'):
        env.pop(key, None)
    proc = sp.Popen([str(harness), str(root), scenario, name, str(cancel_after), str(a.limit * 1000)],
                    env=env, cwd=home, stdout=sp.PIPE, stderr=sp.PIPE, text=True)
    peak = 0
    started = time.monotonic()
    while proc.poll() is None:
        peak = max(peak, tree_bytes(root) - baseline)
        if time.monotonic() - started > a.limit + 30:
            proc.kill()
            break
        time.sleep(0.2)
    out, err = proc.communicate()
    shutil.rmtree(home, ignore_errors=True)
    line = next((x for x in out.splitlines() if x.startswith('MEASURE_JSON ')), '')
    if not line:
        raise RuntimeError('%s/%s produced no result: %s %s' % (scenario, name, out[-400:], err[-400:]))
    row = json.loads(line[len('MEASURE_JSON '):])
    row['space_peak_mib'] = round(peak / 1048576.0, 1)
    row['exit'] = proc.returncode
    row['scenario'] = scenario
    row['cancel_after_ms'] = cancel_after
    return row


def median(rows, key):
    values = [r[key] for r in rows if isinstance(r.get(key), (int, float)) and r[key] >= 0]
    return round(statistics.median(values), 1) if values else None


fixture = build_fixtures()
print('fixture', json.dumps(fixture, sort_keys=True), flush=True)
plan = [(('test', 'many.zip', 0), 1),
        (('extract', 'many.zip', 0), a.repeats), (('extract', 'many.zip', 1500), a.repeats),
        (('list', 'many.zip', 0), 1)]
if a.only:
    wanted = set(a.only.split(','))
    plan = [item for item in plan if item[0][0] in wanted]
runs = []
verified = None
for (scenario, name, cancel), count in plan:
    for _ in range(count):
        row = run(scenario, name, cancel)
        runs.append(row)
        print('%-8s %-9s cancel=%-5d wall=%6.0f ms  stall_max=%4d ms  over100=%2d  cancel_lat=%5s ms  '
              'gui_peak=%5s MiB  child_peak=%5s MiB  space=%5s MiB  exit=%d  %s'
              % (scenario, name, cancel, row['wall_ms'], row['max_stall_ms'], row['over100'],
                 row.get('cancel_latency_ms'), round((row['gui_peak_kb'] or 0) / 1024.0),
                 round((row['child_peak_kb'] or 0) / 1024.0), row['space_peak_mib'], row['exit'],
                 row['status'].split('\u00b7')[0].strip()), flush=True)
    # The finished extraction of the fixed set is checked against the archive
    # itself, so a timing run can never hide truncated or swapped output.
    if scenario == 'extract' and cancel == 0 and verified is None and any(r['exit'] == 0 for r in runs[-count:]):
        verified = verify_bytes(root / name, root)
        print('sha256 sample', json.dumps(verified, sort_keys=True), flush=True)

groups = {}
for row in runs:
    groups.setdefault((row['scenario'], row['cancel_after_ms']), []).append(row)
summary = []
for (scenario, cancel), rows in groups.items():
    summary.append({'scenario': scenario, 'cancel_after_ms': cancel, 'runs': len(rows),
                    'wall_ms': median(rows, 'wall_ms'), 'max_stall_ms': max(r['max_stall_ms'] for r in rows),
                    'over100': max(r['over100'] for r in rows), 'over250': max(r['over250'] for r in rows),
                    'cancel_latency_ms': median(rows, 'cancel_latency_ms'),
                    'gui_peak_mib': round((median(rows, 'gui_peak_kb') or 0) / 1024.0, 1),
                    'child_peak_mib': round((median(rows, 'child_peak_kb') or 0) / 1024.0, 1),
                    'space_peak_mib': max(r['space_peak_mib'] for r in rows),
                    'status': sorted({r['status'] for r in rows}),
                    'failures': sum(1 for r in rows if r['exit'] != 0)})
print()
print('%-8s %-6s %-8s %-9s %-9s %-7s %-8s %-9s %-8s %s' % ('scenario', 'cancel', 'wall ms', 'stall max',
      'cancel lat', 'over250', 'gui MiB', 'child MiB', 'space', 'fail'))
for s in summary:
    print('%-8s %-6s %-8s %-9s %-9s %-7s %-8s %-9s %-8s %s' % (s['scenario'], s['cancel_after_ms'], s['wall_ms'],
          s['max_stall_ms'], s['cancel_latency_ms'], s['over250'], s['gui_peak_mib'],
          s['child_peak_mib'], s['space_peak_mib'], s['failures']))

report = {'fixture': fixture, 'runs': runs, 'verified': verified, 'summary': summary}
if a.out:
    Path(a.out).write_text(json.dumps(report, ensure_ascii=False, indent=1), encoding='utf-8')
    print('\nreport', a.out)

if a.compare:
    before = {tuple([s['scenario'], s['cancel_after_ms']]): s for s in
              json.loads(Path(a.compare).read_text(encoding='utf-8'))['summary']}
    print('\n%-8s %-6s %-30s %-30s %s' % ('scenario', 'cancel', 'before', 'after', 'delta'))
    improved = 0
    for s in summary:
        old = before.get((s['scenario'], s['cancel_after_ms']))
        if not old:
            continue
        delta = []
        for key in ('wall_ms', 'max_stall_ms', 'cancel_latency_ms'):
            if s[key] is None or old.get(key) is None:
                continue
            change = s[key] - old[key]
            delta.append('%s %+.0f' % (key.replace('_ms', ''), change))
            if key != 'wall_ms' and change < -20:
                improved += 1
        print('%-8s %-6s %-30s %-30s %s' % (s['scenario'], s['cancel_after_ms'],
              'wall=%s stall=%s lat=%s' % (old['wall_ms'], old['max_stall_ms'], old['cancel_latency_ms']),
              'wall=%s stall=%s lat=%s' % (s['wall_ms'], s['max_stall_ms'], s['cancel_latency_ms']),
              ', '.join(delta)))
    print('significant stall/latency improvements:', improved)

# A timing result never excuses wrong bytes: fail the run on any mismatch.
if verified and verified['mismatched']:
    sys.exit('extracted data differs from the archive: %d of %d sampled' %
             (verified['mismatched'], verified['sampled']))