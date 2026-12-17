"""Windows smoke test for worker.exe with names valid on NTFS.

Covers archive add/list/preview/test/extract, password updates, volumes,
tar updates, copy/move and split/combine. Requires Qt bin on PATH or --qt-bin.
"""
import argparse
import base64
import json
import os
from pathlib import Path
import secrets
import shutil
import subprocess as sp
import sys


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('worker', type=Path)
    ap.add_argument('--out', type=Path, required=True)
    ap.add_argument('--qt-bin', type=Path, required=True)
    args = ap.parse_args()
    worker = args.worker.resolve()
    root = args.out.resolve()
    if root.exists():
        shutil.rmtree(root)
    root.mkdir(parents=True)
    env = dict(os.environ, PATH=str(args.qt_bin.resolve()) + os.pathsep + os.environ['PATH'])

    def invoke(req, timeout=30, extra=None):
        payload = json.dumps(req, ensure_ascii=False) + '\n'
        if extra is not None:
            payload += json.dumps(extra) + '\n'
        p = sp.run([str(worker)], input=payload.encode('utf-8'), capture_output=True,
                   env=env, timeout=timeout)
        lines = [json.loads(x) for x in p.stdout.decode('utf-8', 'replace').splitlines() if x.strip()]
        return p.returncode, lines
    def ok(req, extra=None, timeout=30):
        rc, lines = invoke(req, timeout, extra)
        assert rc == 0 and lines and lines[-1].get('done'), (req.get('op'), rc, lines[-1] if lines else None)
        return lines[-1]
    def update(arc, revision, **fields):
        req = dict(op='update', paths=[str(arc)], revision=revision, **fields)
        rc, lines = invoke(req, 40, {'commit': True})
        assert rc == 0 and lines and lines[-1].get('done'), ('update', fields.get('action'), rc, lines[-1] if lines else None)
        assert any(x.get('ready') for x in lines), 'no ready event'
        return lines[-1]

    # --- basic archive lifecycle ---
    src = root / 'вход'
    src.mkdir()
    (src / 'тест 1.txt').write_text('hello', encoding='utf-8')
    (src / 'sub').mkdir()
    (src / 'sub' / 'b.bin').write_bytes(bytes(range(32)))
    dst = root / 'out'
    dst.mkdir()
    for suffix in ('zip', '7z', 'tar'):
        arc = dst / ('base.' + suffix)
        ok({'op': 'add', 'paths': [str(src)], 'dest': str(dst), 'name': arc.name})
        info = ok({'op': 'list', 'paths': [str(arc)]})
        paths = {x['path'] for x in info['items']}
        assert 'вход/тест 1.txt' in paths, paths
        assert info['summary']['files'] == 2 and info['summary']['folders'] >= 2, info['summary']
        ok({'op': 'test', 'paths': [str(arc)]})
        view = ok({'op': 'preview', 'paths': [str(arc)], 'members': ['вход/тест 1.txt']})
        assert base64.b64decode(view['preview']) == b'hello'
        outdir = root / ('ex-' + suffix)
        outdir.mkdir()
        ok({'op': 'extract', 'paths': [str(arc)], 'dest': str(outdir)})
        assert (outdir / 'вход' / 'тест 1.txt').read_text(encoding='utf-8') == 'hello'
        assert (outdir / 'вход' / 'sub' / 'b.bin').read_bytes() == bytes(range(32))
        print('BASIC PASS', suffix)

    # --- encrypted zip/7z update lifecycle ---
    pw = secrets.token_hex(8)
    for suffix in ('zip', '7z'):
        arc = dst / ('secret.' + suffix)
        ok({'op': 'add', 'paths': [str(src)], 'dest': str(dst), 'name': arc.name, 'password': pw})
        info = ok({'op': 'list', 'paths': [str(arc)], 'password': pw})
        assert any(x['encrypted'] for x in info['items'] if not x['folder']), info
        rev = info['revision']
        ans = update(arc, rev, password=pw, protected=True, action='edit',
                     members=['вход/тест 1.txt'], body=base64.b64encode(b'changed').decode())
        view = ok({'op': 'preview', 'paths': [str(arc)], 'password': pw, 'members': ['вход/тест 1.txt']})
        assert base64.b64decode(view['preview']) == b'changed'
        rev = ans['revision']
        ans = update(arc, rev, password=pw, protected=True, action='rename', members=['вход/тест 1.txt'], name='новое.txt')
        rev = ans['revision']
        extra = root / 'доп.txt'
        extra.write_bytes(b'extra')
        ans = update(arc, rev, password=pw, protected=True, action='add', sources=[str(extra)])
        assert 'доп.txt' in {x['path'] for x in ans['items']}
        rev = ans['revision']
        ans = update(arc, rev, password=pw, protected=True, action='delete', members=['доп.txt'])
        assert 'доп.txt' not in {x['path'] for x in ans['items']}
        print('UPDATE PASS', suffix)

    # --- tar update edit ---
    tar = dst / 'base.tar'
    rev = ok({'op': 'list', 'paths': [str(tar)]})['revision']
    ans = update(tar, rev, action='edit', members=['вход/тест 1.txt'], body=base64.b64encode(b'new!').decode())
    view = ok({'op': 'preview', 'paths': [str(tar)], 'members': ['вход/тест 1.txt']})
    assert base64.b64decode(view['preview']) == b'new!'
    print('TAR UPDATE PASS')

    # --- copy/move with conflicts ---
    csrc = root / 'src-copy'
    csrc.mkdir()
    (csrc / 'a.txt').write_text('a', encoding='utf-8')
    (csrc / 'b.txt').write_text('b', encoding='utf-8')
    cdst = root / 'dst-copy'
    cdst.mkdir()
    ok({'op': 'copy', 'paths': [str(csrc)], 'dest': str(cdst), 'policy': 'skip'})
    assert (cdst / 'src-copy' / 'a.txt').read_text(encoding='utf-8') == 'a'
    ok({'op': 'copy', 'paths': [str(csrc / 'a.txt')], 'dest': str(cdst), 'policy': 'skip'})
    (csrc / 'a.txt').write_text('changed', encoding='utf-8')
    ok({'op': 'copy', 'paths': [str(csrc / 'a.txt')], 'dest': str(cdst), 'policy': 'rename'})
    assert (cdst / 'a (1).txt').read_text(encoding='utf-8') == 'changed'
    ok({'op': 'move', 'paths': [str(csrc / 'b.txt')], 'dest': str(cdst), 'policy': 'replace'})
    assert not (csrc / 'b.txt').exists() and (cdst / 'b.txt').read_text(encoding='utf-8') == 'b'
    print('COPY/MOVE PASS')

    # --- split and combine ---
    big = root / 'big.bin'
    big.write_bytes(secrets.token_bytes(300000))
    splitdir = root / 'split'
    splitdir.mkdir()
    ok({'op': 'split', 'paths': [str(big)], 'dest': str(splitdir), 'bytes': 100000})
    parts = sorted(splitdir.glob('big.bin.*'))
    assert len(parts) == 3, parts
    join = root / 'joined'
    join.mkdir()
    ok({'op': 'combine', 'paths': [str(parts[0])], 'dest': str(join)})
    assert (join / 'big.bin').read_bytes() == big.read_bytes()
    print('SPLIT/COMBINE PASS')

    # --- progress events from the engine (CR/BS delimited records) ---
    prog = root / 'progress.bin'
    prog.write_bytes(secrets.token_bytes(16 * 1024 * 1024))
    rc, lines = invoke({'op': 'add', 'paths': [str(prog)], 'dest': str(dst), 'name': 'progress.7z'})
    assert rc == 0 and lines[-1].get('done'), ('progress add', rc, lines[-1] if lines else None)
    pcts = [x['progress'] for x in lines if 'progress' in x]
    assert len(pcts) >= 2 and max(pcts) > 0, pcts
    print('PROGRESS PASS', len(pcts), 'events, max', max(pcts))
    print('WINDOWS WORKER SMOKE OK')


if __name__ == '__main__':
    main()
