"""GUI + worker.exe jobs on an isolated Windows desktop.

Covers, with a real GUI process on a private desktop (CreateDesktopW):
  * opening an archive through the asynchronous worker job (Cyrillic names),
  * a password-protected archive (the key reaches worker.exe through stdin,
    never through a command line, a log or a settings file),
  * the shared operation queue (one running job, two queued Test jobs),
  * Cancel of a long extraction (no hang, no orphan worker, original intact),
  * a ZIP inside a 7z reopened in the GUI, then rekeyed and edited.

Requires a build made with -DSEZ7_WINDOWS_TEST_HOOKS=ON: SEZ7_NAV, SEZ7_JOB,
SEZ7_NESTED, SEZ7_PASSWORD, SEZ7_WAIT_JOB, SEZ7_JOB_MS, SEZ7_CANCEL_AFTER_MS.
worker.exe, 7zz.exe and 7z.dll must sit next to the GUI binary.

The password is handed to the GUI through the SEZ7_PASSWORD test hook only: the
hook types it into the modal prompt exactly as a user would and never prints it.
"""
import argparse
import base64
import ctypes as ct
from ctypes import wintypes as wt
import hashlib
import json
import os
from pathlib import Path
import re
import secrets
import shutil
import struct
import subprocess as sp
import sys
import threading
import time

user32 = ct.WinDLL('user32', use_last_error=True)
user32.CreateDesktopW.argtypes = [wt.LPCWSTR, wt.LPCWSTR, wt.LPCWSTR, wt.DWORD, wt.DWORD, wt.LPVOID]
user32.CreateDesktopW.restype = wt.HANDLE
user32.CloseDesktop.argtypes = [wt.HANDLE]
user32.CloseDesktop.restype = wt.BOOL


def require(ok, message):
    if not ok:
        raise SystemExit(message)


def sha256(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def png_size(path):
    data = Path(path).read_bytes()
    require(data[:8] == b'\x89PNG\r\n\x1a\n' and data[12:16] == b'IHDR', f'not a PNG: {path}')
    return struct.unpack('>II', data[16:24])


def leftovers(folder):
    """Temporary staging entries the worker or the GUI may leave behind."""
    if not Path(folder).is_dir():
        return []
    return sorted(p.name for p in Path(folder).iterdir() if p.name.startswith('.7zip-'))


def files_under(folder):
    return sum(1 for p in Path(folder).rglob('*') if p.is_file()) if Path(folder).is_dir() else 0


def kv(text, key):
    """First `key=value` (hook values never contain spaces)."""
    m = re.search(rf'(?:^|\s){re.escape(key)}=(\S+)', text, re.M)
    return m.group(1) if m else None


def kv_int(text, key, default=None):
    value = kv(text, key)
    return int(value) if value is not None and value.lstrip('-').isdigit() else default


def job_counts(text):
    """active/queued from the last `job.after` report of the queue."""
    found = re.findall(r'job\.after active=(\d+) queued=(\d+)', text)
    require(found, 'no job queue report in the hook output')
    return int(found[-1][0]), int(found[-1][1])


def row_state(text):
    """queued/finished/cancelled rows from the last `job.rows` report."""
    found = re.findall(r'job\.rows queued=(\d+) finished=(\d+) cancelled=(\d+)', text)
    require(found, 'no job row report in the hook output')
    return tuple(int(x) for x in found[-1])


def panel_rows(text, tag):
    """Rows of one panel dump, with names rebuilt from their code points."""
    rows = []
    active = False
    for line in text.splitlines():
        if line.startswith(tag + ' '):
            active = True
            continue
        m = re.match(r'\s*\[([FD])\] (.+?) size=(\d+) cps=\[([0-9a-f ]*)\]', line)
        if active and m:
            rows.append({'kind': m.group(1), 'path': m.group(2),
                         'cps': ''.join(chr(int(c, 16)) for c in m.group(4).split())})
        elif active and line.strip() and not line.startswith(' '):
            active = False
    return rows


def worker_cmdlines():
    """Command lines of every live worker.exe, as the OS reports them."""
    if shutil.which('wmic'):
        out = sp.run(['wmic', 'process', 'where', "name='worker.exe'", 'get',
                      'CommandLine', '/format:list'],
                     capture_output=True, text=True, encoding='utf-8',
                     errors='replace', timeout=60)
        # An empty value means the process was already gone: not a sample.
        return [line.split('=', 1)[1].strip() for line in out.stdout.splitlines()
                if line.strip().startswith('CommandLine=') and line.split('=', 1)[1].strip()]
    out = sp.run(['powershell.exe', '-NoProfile', '-NonInteractive', '-Command',
                  "(Get-CimInstance Win32_Process -Filter \"Name='worker.exe'\" | "
                  "Select-Object -ExpandProperty CommandLine)"],
                 capture_output=True, text=True, encoding='utf-8', errors='replace',
                 timeout=60)
    return [x.strip() for x in out.stdout.splitlines() if x.strip()]


class Desktop:
    """A private desktop: nothing appears on the user's screen."""

    def __init__(self):
        self.name = f'7zip-gui-jobs-{os.getpid()}'
        self.handle = None

    def __enter__(self):
        self.handle = user32.CreateDesktopW(self.name, None, None, 0, 0x000F01FF, None)
        require(bool(self.handle), f'CreateDesktopW failed: {ct.get_last_error()}')
        return self

    def __exit__(self, *exc):
        if self.handle:
            user32.CloseDesktop(self.handle)
            self.handle = None


def run_gui(exe, env, desktop, timeout=120, watch_workers=False):
    """Run the GUI on `desktop`, sampling worker.exe command lines meanwhile."""
    info = sp.STARTUPINFO()
    info.dwFlags |= sp.STARTF_USESHOWWINDOW
    info.wShowWindow = 1
    info.lpDesktop = desktop
    start = time.time()
    proc = sp.Popen([str(exe)], cwd=str(exe.parent), env=env, stdin=sp.DEVNULL,
                    stdout=sp.PIPE, stderr=sp.STDOUT, startupinfo=info)
    lines = []

    def reader():
        for raw in proc.stdout:
            lines.append(raw.decode('utf-8', 'replace').rstrip('\r\n'))

    thread = threading.Thread(target=reader, daemon=True)
    thread.start()
    samples = []
    while proc.poll() is None and time.time() - start < timeout:
        if watch_workers:
            try:
                samples.extend(worker_cmdlines())
            except (OSError, sp.SubprocessError):
                pass
            time.sleep(0.05)
        else:
            time.sleep(0.05)
    hung = proc.poll() is None
    if hung:
        proc.kill()
    thread.join(5)
    rc = proc.wait()
    return {'rc': rc if not hung else 124, 'hung': hung, 'elapsed': time.time() - start,
            'text': '\n'.join(lines), 'workers': samples}


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--exe', type=Path, required=True, help='7zip-gui.exe of a test build')
    ap.add_argument('--out', type=Path, required=True, help='fresh directory for fixtures')
    ap.add_argument('--qt-bin', type=Path, required=True)
    ap.add_argument('--qt-plugins', type=Path, required=True)
    ap.add_argument('--worker', type=Path, help='worker.exe (default: next to --exe)')
    ap.add_argument('--skip-smoke', action='store_true', help='skip tests/windows_gui_smoke.py')
    args = ap.parse_args()

    root = args.out.resolve()
    require(not root.exists(), f'--out must not exist: {root}')
    root.mkdir(parents=True)
    exe = args.exe.resolve()
    require(exe.is_file(), f'missing GUI executable: {exe}')
    worker_exe = (args.worker or exe.with_name('worker.exe')).resolve()
    require(worker_exe.is_file(), f'missing worker: {worker_exe}')

    for name in ('appdata', 'localappdata', 'temp'):
        (root / name).mkdir()
    base = dict(os.environ,
                PATH=str(args.qt_bin.resolve()) + os.pathsep + os.environ['PATH'],
                QT_PLUGIN_PATH=str(args.qt_plugins.resolve()),
                APPDATA=str(root / 'appdata'), LOCALAPPDATA=str(root / 'localappdata'),
                TEMP=str(root / 'temp'), TMP=str(root / 'temp'))
    base.pop('QT_QPA_PLATFORM', None)

    def gui_env(**extra):
        env = dict(base, QT_QPA_PLATFORM='windows', SEZ7_LANG='ru')
        env.update({k: str(v) for k, v in extra.items()})
        return env

    # ---- worker.exe: same JSON-over-stdin protocol the GUI uses ----
    def worker_raw(req, extra=None, timeout=240):
        payload = json.dumps(req, ensure_ascii=False) + '\n'
        payload += json.dumps(extra if extra is not None
                              else {'action': 'replace', 'commit': True}) + '\n'
        proc = sp.run([str(worker_exe)], input=payload.encode('utf-8'),
                      capture_output=True, env=base, timeout=timeout)
        events = [json.loads(x) for x in proc.stdout.decode('utf-8', 'replace').splitlines()
                  if x.strip()]
        return proc.returncode, events

    def worker_ok(req, extra=None, timeout=240):
        rc, events = worker_raw(req, extra, timeout)
        last = events[-1] if events else {}
        require(rc == 0 and last.get('done'), f'{req.get("op")} failed: rc={rc} {last}')
        return last

    def worker_fails(req, errors, extra=None):
        rc, events = worker_raw(req, extra)
        last = events[-1] if events else {}
        allowed = {errors} if isinstance(errors, str) else set(errors)
        require(rc == 1 and last.get('error') in allowed,
                f'{req.get("op")} should fail with {sorted(allowed)}: rc={rc} {last}')

    def add_archive(path, paths, **options):
        return worker_ok(dict(op='add', paths=[str(p) for p in paths], dest=str(path.parent),
                              name=path.name, **options))

    # A folder with many files: extraction takes seconds, so a job is really
    # running while Cancel or the queue hooks fire.
    heavy_src = root / 'тяжёлый' / 'набор'
    heavy_src.mkdir(parents=True)
    for i in range(120):
        sub = heavy_src / f'папка {i:03d}'
        sub.mkdir()
        for j in range(80):
            (sub / f'файл {j:03d}.txt').write_bytes(f'{i}-{j}-'.encode() * 200)
    heavy_expected = files_under(heavy_src)

    # =====================================================================
    # 1. The listing arrives from an asynchronous worker job.
    # =====================================================================
    flat_dir = root / 'плоский'
    flat_dir.mkdir()
    flat_files = [flat_dir / 'Отчёт за 2026.txt', flat_dir / 'план работ.txt']
    flat_files[0].write_text('Тест кириллицы\n', encoding='utf-8')
    flat_files[1].write_text('план\n', encoding='utf-8')
    flat_arc = flat_dir / 'плоский.7z'
    add_archive(flat_arc, flat_files)
    flat_before = sha256(flat_arc)

    with Desktop() as desktop:
        shot = root / 'open.png'
        run = run_gui(exe, gui_env(SEZ7_NAV=flat_arc, SEZ7_WAIT_JOB='1', SEZ7_JOB='test',
                                   SEZ7_SHOT=shot), desktop, 90)
        text = run['text']
        require(run['rc'] == 0 and not run['hung'], f'open: rc={run["rc"]}\n{text[:800]}')
        require(kv_int(text, 'settled') == 1 and kv_int(text, 'listed') == 1,
                f'open: the listing did not settle\n{text[:1200]}')
        require(kv_int(text, 'saw_job') == 1,
                'open: the listing did not come from a running worker job')
        require(kv(text, 'job.result') == 'ok', f'open: the Test job failed\n{text[:1200]}')
        require(kv_int(text, 'drained') == 1, 'open: the operation queue did not drain')
        rows = panel_rows(text, 'panel.before')
        names = {row['cps'] for row in rows}
        require('Отчёт за 2026.txt' in names and 'план работ.txt' in names,
                f'open: Cyrillic entries missing: {sorted(names)}')
        require(all(row['cps'] == row['path'] for row in rows),
                f'open: an entry name is not the original UTF-16 text: {rows}')
        require(sha256(flat_arc) == flat_before, 'open: a list job modified the archive')
        require(not leftovers(flat_dir), f'open: temporary files left: {leftovers(flat_dir)}')
        size = png_size(shot)
        require(size[0] >= 900 and size[1] >= 600, f'open: unexpected screenshot size {size}')
        print('OPEN PASS', size, sorted(names))

    # =====================================================================
    # 2. Password archive: the key travels inside the JSON request on stdin.
    # =====================================================================
    secret = secrets.token_urlsafe(9)
    secret_dir = root / 'секрет'
    secret_dir.mkdir()
    secret_arc = secret_dir / 'heavy-enc.7z'
    add_archive(secret_arc, [heavy_src], password=secret, hideNames=True)
    worker_ok({'op': 'list', 'paths': [str(secret_arc)], 'password': secret})
    worker_fails({'op': 'test', 'paths': [str(secret_arc)]}, {'password', 'backend'})
    secret_before = sha256(secret_arc)

    secret_out = secret_dir / 'набор'
    with Desktop() as desktop:
        # Extract Here on the encrypted archive: the worker lives for seconds,
        # so its command line is sampled while it really runs.
        run = run_gui(exe, gui_env(SEZ7_NAV=secret_arc, SEZ7_WAIT_JOB='1', SEZ7_JOB='extract',
                                   SEZ7_PASSWORD=secret, SEZ7_JOB_MS=180000),
                      desktop, 240, watch_workers=True)
        text = run['text']
        require(run['rc'] == 0 and not run['hung'], f'password: rc={run["rc"]}\n{text[:800]}')
        require(secret not in text, 'password: the key leaked into the GUI output')
        require(kv_int(text, 'prompts', 0) >= 1, f'password: the prompt was not answered\n{text[:800]}')
        require(kv_int(text, 'settled') == 1 and kv_int(text, 'listed') == 1,
                f'password: the listing did not settle\n{text[:1200]}')
        require(kv_int(text, 'encrypted') == 1, 'password: the panel is not marked encrypted')
        rows = panel_rows(text, 'panel.before')
        require([r for r in rows if r['cps'] == 'набор'],
                f'password: the entry is missing after the retry: {rows}')
        require(kv(text, 'job.result') == 'ok', f'password: the extraction failed\n{text[:1200]}')
        require(files_under(secret_out) == heavy_expected,
                f'password: extracted {files_under(secret_out)} of {heavy_expected} files')
        require(sha256(secret_arc) == secret_before, 'password: the archive was modified')
        require(not leftovers(secret_dir), f'password: temporary files left: {leftovers(secret_dir)}')
        require(len(run['workers']) >= 2,
                f'password: worker.exe command lines were barely sampled: {run["workers"]}')
        for line in run['workers']:
            require(secret not in line, f'password: the key is on a command line: {line}')
            require(line.strip('"').lower().endswith('worker.exe'),
                    f'password: worker.exe received arguments: {line!r}')
        print('PASSWORD PASS samples=', len(run['workers']))

    # No file in the sandbox - settings, screenshots, logs - may carry the key.
    for path in root.rglob('*'):
        if path.is_file() and path.stat().st_size < 8_000_000:
            require(secret.encode() not in path.read_bytes(),
                    f'password: the key was persisted in {path}')
    settings_files = sorted((root / 'appdata').rglob('*.ini'))
    for path in settings_files:
        text = path.read_text(encoding='utf-8', errors='replace').lower()
        require('password' not in text and 'passwords' not in text,
                f'password: the settings file mentions credentials: {path}')
    print('PASSWORD SETTINGS PASS files=', [p.name for p in settings_files])

    # =====================================================================
    # 3. The operation queue: one running job, two queued Test jobs.
    # =====================================================================
    queue_dir = root / 'очередь'
    queue_dir.mkdir()
    queue_arc = queue_dir / 'heavy.7z'
    add_archive(queue_arc, [heavy_src])
    queue_before = sha256(queue_arc)
    extracted = queue_dir / 'набор'
    require(not extracted.exists(), 'queue: the destination must be clean before the run')

    queue_shot = root / 'queue.png'
    with Desktop() as desktop:
        run = run_gui(exe, gui_env(SEZ7_NAV=queue_arc, SEZ7_WAIT_JOB='1', SEZ7_JOB='queue',
                                   SEZ7_JOB_MS=180000, SEZ7_SHOT_RUNNING=queue_shot),
                      desktop, 240)
        text = run['text']
        require(run['rc'] == 0 and not run['hung'], f'queue: rc={run["rc"]}\n{text[-800:]}')
        require(kv_int(text, 'job.queue.primary') == 1, 'queue: the first job never started')
        require(kv_int(text, 'job.queue.pending') == 1,
                f'queue: the Test jobs were not queued\n{text[-1200:]}')
        require(kv_int(text, 'job.queue.drained') == 1, 'queue: the queue did not finish')
        active, queued = job_counts(text)
        require(active == 0 and queued == 0,
                f'queue: jobs still reported after the drain: {active}/{queued}')
        waiting, finished, cancelled = row_state(text)
        require(waiting == 0 and finished >= 3 and cancelled == 0,
                f'queue: the queued jobs did not all run to completion: '
                f'waiting={waiting} finished={finished} cancelled={cancelled}')
        require(sha256(queue_arc) == queue_before, 'queue: the source archive was modified')
        require(files_under(extracted) == heavy_expected,
                f'queue: extracted {files_under(extracted)} of {heavy_expected} files')
        require(not leftovers(queue_dir), f'queue: temporary files left: {leftovers(queue_dir)}')
        size = png_size(queue_shot)   # the Operations window while 1 job runs, 2 wait
        require(size[0] >= 400 and size[1] >= 120,
                f'queue: unexpected Operations screenshot size {size}')
        print('QUEUE PASS files=', heavy_expected, 'elapsed=', round(run['elapsed'], 1), size)

    # =====================================================================
    # 4. Cancel a long extraction: the queue ends, the child dies, the
    #    original is intact and the staging directory is cleaned up.
    # =====================================================================
    cancel_dir = root / 'отмена'
    cancel_dir.mkdir()
    cancel_arc = cancel_dir / 'heavy.7z'
    shutil.copy2(queue_arc, cancel_arc)
    cancel_before = sha256(cancel_arc)
    cancel_out = cancel_dir / 'набор'
    require(not cancel_out.exists(), 'cancel: the destination must be clean before the run')

    with Desktop() as desktop:
        run = run_gui(exe, gui_env(SEZ7_NAV=cancel_arc, SEZ7_WAIT_JOB='1', SEZ7_JOB='cancel',
                                   SEZ7_CANCEL_AFTER_MS='2000', SEZ7_JOB_MS='30000'),
                      desktop, 120)
        cancel_elapsed = run['elapsed']
        text = run['text']
        require(run['rc'] == 0 and not run['hung'],
                f'cancel: the GUI hung on Cancel\n{text[-1200:]}')
        require(kv_int(text, 'job.cancel.started') == 1, 'cancel: the extraction never started')
        require(kv_int(text, 'job.cancel.requested') == 1, 'cancel: Cancel was not sent')
        require(kv_int(text, 'job.cancel.drained') == 1,
                f'cancel: the queue never drained after Cancel\n{text[-1200:]}')
        active, queued = job_counts(text)
        require(active == 0 and queued == 0, f'cancel: a job survived Cancel: {active}/{queued}')
        waiting, finished, cancelled = row_state(text)
        require(waiting == 0 and cancelled == 1,
                f'cancel: no row reports Cancelled: waiting={waiting} finished={finished} '
                f'cancelled={cancelled}')
        require(sha256(cancel_arc) == cancel_before, 'cancel: the archive was corrupted')
        partial = files_under(cancel_out)
        require(partial < heavy_expected, f'cancel: the extraction finished anyway ({partial})')
        require(not worker_cmdlines(), 'cancel: worker.exe is still running after the GUI exited')
        stale = leftovers(cancel_dir)
        # The worker publishes only after a verified copy, so an interrupted
        # extraction leaves its staging directory behind (swept by the next job).
        staged = [files_under(cancel_dir / n) for n in stale if not n.endswith('.lock')]
        print('CANCEL PASS published=', partial, '/', heavy_expected,
              'secs=', round(run['elapsed'], 1), 'staged=', staged, 'stale=', stale)

        # A killed worker's verified leftovers are swept by the next operation
        # in the same folder; that run must also complete normally.
        run = run_gui(exe, gui_env(SEZ7_NAV=cancel_arc, SEZ7_WAIT_JOB='1', SEZ7_JOB='extract',
                                   SEZ7_JOB_MS=180000), desktop, 240)
        text = run['text']
        require(run['rc'] == 0 and not run['hung'], f'cancel: the rerun failed\n{text[-800:]}')
        require(kv_int(text, 'drained') == 1, 'cancel: the rerun did not finish')
        require(files_under(cancel_out) == heavy_expected,
                f'cancel: the rerun extracted {files_under(cancel_out)} of {heavy_expected}')
        require(sha256(cancel_arc) == cancel_before, 'cancel: the rerun changed the archive')
        require(not leftovers(cancel_dir),
                f'cancel: temporary files survived the next job: {leftovers(cancel_dir)}')
        require(cancel_elapsed < run['elapsed'],
                f'cancel: Cancel did not cut the operation short '
                f'({cancel_elapsed:.1f}s vs {run["elapsed"]:.1f}s for a full extraction)')
        print('CANCEL RECOVERY PASS', round(run['elapsed'], 1))

    # =====================================================================
    # 5. A ZIP inside a 7z: reopen in the GUI, rekey, edit, reopen again.
    # =====================================================================
    key_a, key_b = f'keyA-{secrets.token_hex(4)}', f'keyB-{secrets.token_hex(4)}'
    chain_dir = root / 'цепочка'
    inner_src = chain_dir / 'внутренние'
    inner_src.mkdir(parents=True)
    (inner_src / 'внутри.txt').write_text('внутренний текст\n', encoding='utf-8')
    (inner_src / 'ещё.txt').write_text('ещё\n', encoding='utf-8')
    inner = chain_dir / 'inner.zip'
    add_archive(inner, [inner_src], password=key_a)
    outer = chain_dir / 'outer.7z'
    add_archive(outer, [inner])
    outer_before = sha256(outer)
    worker_ok({'op': 'list', 'paths': [str(outer)]})
    worker_ok({'op': 'list', 'paths': [str(outer)], 'chain': ['inner.zip'], 'password': key_a})

    with Desktop() as desktop:
        run = run_gui(exe, gui_env(SEZ7_NAV=outer, SEZ7_WAIT_JOB='1', SEZ7_NESTED='inner.zip'),
                      desktop, 90)
        text = run['text']
        require(run['rc'] == 0 and not run['hung'], f'chain: open failed\n{text[-800:]}')
        require(kv_int(text, 'settled') == 1, 'chain: the outer archive did not settle')
        require(kv_int(text, 'nested.reveal') == 1, 'chain: the inner archive is not listed')
        require(kv_int(text, 'nested.settled') == 1, 'chain: the nested job did not settle')
        rows = panel_rows(text, 'panel.nested')
        require([r for r in rows if r['cps'] == 'внутренние'],
                f'chain: the nested layer has no Cyrillic entry: {rows}')
        require(sha256(outer) == outer_before, 'chain: opening changed the outer archive')

        # Rekey the inner ZIP through the worker, then edit one member.
        info = worker_ok({'op': 'list', 'paths': [str(inner)], 'password': key_a})
        worker_ok({'op': 'update', 'paths': [str(inner)], 'revision': info['revision'],
                   'password': key_a, 'newPassword': key_b, 'action': 'rekey',
                   'protected': True})
        worker_fails({'op': 'test', 'paths': [str(inner)], 'password': key_a}, 'backend')
        worker_ok({'op': 'test', 'paths': [str(inner)], 'password': key_b})
        info = worker_ok({'op': 'list', 'paths': [str(inner)], 'password': key_b})
        changed = 'изменено\n'
        worker_ok({'op': 'update', 'paths': [str(inner)], 'revision': info['revision'],
                   'password': key_b, 'protected': True, 'action': 'edit',
                   'members': ['внутренние/внутри.txt'],
                   'body': base64.b64encode(changed.encode()).decode()})
        view = worker_ok({'op': 'preview', 'paths': [str(inner)], 'password': key_b,
                          'members': ['внутренние/внутри.txt']})
        require(base64.b64decode(view['preview']).decode() == changed,
                'chain: the edit inside the rekeyed ZIP did not stick')
        require(sha256(outer) == outer_before, 'chain: the original chain file was changed')

        # Rebuild the outer layer around the rekeyed inner archive and reopen.
        outer2 = chain_dir / 'outer2.7z'
        add_archive(outer2, [inner])
        worker_fails({'op': 'test', 'paths': [str(outer2)], 'chain': ['inner.zip'],
                      'password': key_a}, 'backend')
        worker_ok({'op': 'test', 'paths': [str(outer2)], 'chain': ['inner.zip'],
                   'password': key_b})
        run = run_gui(exe, gui_env(SEZ7_NAV=outer2, SEZ7_WAIT_JOB='1', SEZ7_NESTED='inner.zip',
                                   SEZ7_PASSWORD=key_b), desktop, 90)
        text = run['text']
        require(run['rc'] == 0 and not run['hung'], f'chain: reopen failed\n{text[-800:]}')
        require(key_b not in text, 'chain: the new key leaked into the GUI output')
        require(kv_int(text, 'nested.settled') == 1, 'chain: the rebuilt chain did not settle')
        rows = panel_rows(text, 'panel.nested')
        require([r for r in rows if r['cps'] == 'внутренние'],
                f'chain: the rebuilt chain has no Cyrillic entry: {rows}')
        require(not leftovers(chain_dir), f'chain: temporary files left: {leftovers(chain_dir)}')
        print('CHAIN PASS entries=', sorted(r['cps'] for r in rows))

    # =====================================================================
    # 6. The existing offscreen/private-desktop smoke test stays green.
    # =====================================================================
    if args.skip_smoke:
        print('SMOKE SKIPPED')
    else:
        smoke = Path(__file__).with_name('windows_gui_smoke.py')
        require(smoke.is_file(), f'missing smoke test: {smoke}')
        proc = sp.run([sys.executable, str(smoke), '--exe', str(exe),
                       '--out', str(root / 'smoke'), '--qt-bin', str(args.qt_bin.resolve()),
                       '--qt-plugins', str(args.qt_plugins.resolve())],
                      capture_output=True, text=True, timeout=600)
        output = proc.stdout + proc.stderr
        require(proc.returncode == 0, f'smoke test failed rc={proc.returncode}\n{output[-1500:]}')
        require('WINDOWS GUI SMOKE OK' in output, f'smoke test incomplete\n{output[-800:]}')
        print('SMOKE PASS')

    print('WINDOWS GUI JOBS OK')


if __name__ == '__main__':
    main()