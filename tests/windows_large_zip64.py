"""Windows large ZIP64 + forced-ZIP64 round trip through worker.exe.

Creates a sparse-style >2 GiB file, adds it to a ZIP, checks list/test/extract
and SHA-256; then exercises a small ZIP64 archive produced with Python's
force_zip64. The source file is deleted at the end (use --keep to keep).
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import secrets
import shutil
import subprocess as sp
import sys
import time
import zipfile


def digest(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for chunk in iter(lambda: f.read(1 << 20), b''):
            h.update(chunk)
    return h.hexdigest()


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('worker', type=Path)
    ap.add_argument('--out', type=Path, required=True)
    ap.add_argument('--qt-bin', type=Path, required=True)
    ap.add_argument('--size', type=int, default=(1 << 31) + 4097)
    ap.add_argument('--keep', action='store_true')
    args = ap.parse_args()
    worker = args.worker.resolve()
    root = args.out.resolve()
    if root.exists():
        shutil.rmtree(root)
    out = root / 'out'
    out.mkdir(parents=True)
    env = dict(os.environ, PATH=str(args.qt_bin.resolve()) + os.pathsep + os.environ['PATH'])

    def request(op, path, **extra):
        req = dict(op=op, paths=[str(path)], dest=str(root if op == 'add' else out), **extra)
        p = sp.run([str(worker)], input=(json.dumps(req) + '\n').encode(), capture_output=True,
                   env=env, timeout=300)
        lines = [json.loads(x) for x in p.stdout.decode('utf-8', 'replace').splitlines() if x.strip()]
        assert p.returncode == 0 and lines and lines[-1].get('done'), (op, p.returncode, lines[-1] if lines else None, p.stderr[-300:])
        return lines

    src = root / 'large.bin'
    size = args.size
    free = shutil.disk_usage(root).free
    assert free > size * 3, (free, size)
    with src.open('wb') as f:
        f.write(b'first')
        f.seek(size - 4)
        f.write(b'last')
        f.truncate(size)
    archive = root / 'large.zip'
    t0 = time.monotonic()
    lines = request('add', src, name=archive.name, level=1)
    add_s = time.monotonic() - t0
    assert archive.is_file() and archive.stat().st_size < (16 << 20), archive.stat().st_size if archive.exists() else None
    info = request('list', archive)[-1]
    assert info['items'][0]['size'] == size, info
    request('test', archive)
    lines = request('extract', archive)
    got = out / src.name
    assert got.is_file() and got.stat().st_size == size, (got.exists(), got.stat().st_size if got.exists() else None)
    d1, d2 = digest(src), digest(got)
    assert d1 == d2
    print('LARGE ZIP PASS size=%d archive=%d add=%.1fs sha=%s' % (size, archive.stat().st_size, add_s, d1[:16]))

    # Forced ZIP64 member (extra field + central directory), small and fast.
    forced = root / 'forced.zip'
    with zipfile.ZipFile(forced, 'w', zipfile.ZIP_DEFLATED) as z:
        with z.open('привет.txt', 'w', force_zip64=True) as w:
            w.write('zip64 payload'.encode('utf-8'))
        z.writestr('plain.txt', b'plain')
    fout = root / 'forced'
    fout.mkdir()
    req = dict(op='extract', paths=[str(forced)], dest=str(fout))
    p = sp.run([str(worker)], input=(json.dumps(req) + '\n').encode(), capture_output=True, env=env, timeout=60)
    assert p.returncode == 0 and b'"done":true' in p.stdout, p.stdout[-300:]
    assert (fout / 'привет.txt').read_bytes() == 'zip64 payload'.encode('utf-8')
    assert (fout / 'plain.txt').read_bytes() == b'plain'
    print('FORCED ZIP64 PASS')
    if not args.keep:
        shutil.rmtree(root)
    print('WINDOWS LARGE ZIP64 OK')


if __name__ == '__main__':
    main()
