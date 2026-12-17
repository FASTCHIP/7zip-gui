"""Windows x64 checks for the bundled CLI filters lz4, brotli and lzip.

The worker never links these codecs: it starts them as child processes and
pumps a tar stream through stdin/stdout (src/native.cpp, filterTar/filter), so
the three programs must sit next to worker.exe and must be self-contained.

Two layers are checked:

* the codecs themselves -- ``-c -<level>`` / ``-d -c`` round-trip on binary
  data, the format magic of the produced stream, the PE architecture and the
  imported DLLs (a codec must not need anything beyond the system runtime);
* the same three formats through worker.exe -- add, list, test and extract of a
  Cyrillic tree for tar.br / tar.lz4 / tar.lz and of a Cyrillic file for
  br / lz4 / lz.

Usage: python tests/windows_codecs.py <worker.exe> --qt-bin <dir with Qt5Core.dll>
"""
import argparse
import base64
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess as sp
import sys

# DLLs that ship with Windows itself; anything else has to be delivered.
SYSTEM_DLLS = {'kernel32.dll', 'user32.dll', 'advapi32.dll', 'ole32.dll',
               'oleaut32.dll', 'shell32.dll', 'msvcrt.dll', 'ws2_32.dll',
               'rpcrt4.dll', 'gdi32.dll', 'version.dll'}
SYSTEM_PREFIXES = ('api-ms-win-', 'vcruntime140', 'msvcp140', 'ucrtbase')

# stream magic of the compressed form; None = no fixed header (brotli)
MAGIC = {'lz4': b'\x04\x22\x4d\x18', 'lzip': b'LZIP', 'brotli': None}


def pe_info(path):
    """Architecture and imported DLL names of a PE image, without extra tools."""
    data = path.read_bytes()
    if data[:2] != b'MZ':
        raise AssertionError('%s is not a PE image' % path.name)
    pe = struct.unpack_from('<I', data, 0x3C)[0]
    if data[pe:pe + 4] != b'PE\0\0':
        raise AssertionError('%s has no PE signature' % path.name)
    machine = struct.unpack_from('<H', data, pe + 4)[0]
    sections = struct.unpack_from('<H', data, pe + 6)[0]
    opt_size = struct.unpack_from('<H', data, pe + 20)[0]
    opt = pe + 24
    magic = struct.unpack_from('<H', data, opt)[0]
    directories = opt + (96 if magic == 0x10b else 112)
    import_rva, import_size = struct.unpack_from('<II', data, directories + 8)
    section_table = opt + opt_size
    loadable = []
    for index in range(sections):
        base = section_table + index * 40
        vsize, vaddr, rawsize, rawptr = struct.unpack_from('<IIII', data, base + 8)
        loadable.append((vaddr, vsize, rawptr, rawsize))

    def offset(rva):
        for vaddr, vsize, rawptr, rawsize in loadable:
            if vaddr <= rva < vaddr + max(vsize, rawsize):
                return rawptr + (rva - vaddr)
        raise AssertionError('RVA 0x%x is outside every section of %s' % (rva, path.name))

    dlls, seen = [], set()
    if import_rva:
        entry = offset(import_rva)
        while True:
            descriptor = data[entry:entry + 20]
            if len(descriptor) < 20 or descriptor == b'\0' * 20:
                break
            name_rva = struct.unpack_from('<I', descriptor, 12)[0]
            if not name_rva:
                break
            name_at = offset(name_rva)
            name = data[name_at:data.index(b'\0', name_at)].decode('ascii', 'replace')
            if name.lower() not in seen:
                seen.add(name.lower())
                dlls.append(name)
            entry += 20
    arch = {0x8664: 'x86-64', 0x14c: 'x86'}.get(machine, hex(machine))
    return arch, dlls


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('worker', type=Path)
    ap.add_argument('--qt-bin', type=Path, required=True)
    ap.add_argument('--out', type=Path)
    args = ap.parse_args()
    worker = args.worker.resolve()
    exe_dir = worker.parent
    root = args.out.resolve() if args.out else worker.parent / 'codecs-test'
    if root.exists():
        shutil.rmtree(root)
    root.mkdir(parents=True)
    env = dict(os.environ, PATH=str(args.qt_bin.resolve()) + os.pathsep + os.environ['PATH'])

    codecs = {name: exe_dir / (name + '.exe') for name in ('lz4', 'brotli', 'lzip')}
    for name, path in codecs.items():
        assert path.is_file(), 'missing %s next to worker.exe: %s' % (name, path)
        arch, dlls = pe_info(path)
        assert arch == 'x86-64', (path.name, arch)
        foreign = [d for d in dlls
                   if d.lower() not in SYSTEM_DLLS
                   and not d.lower().startswith(SYSTEM_PREFIXES)]
        assert not foreign, '%s needs extra DLLs: %s' % (path.name, foreign)

    data = ('Привет, мир! строка для проверки кодека %s\n' % 'ё' * 200).encode('utf-8') * 400
    # --- layer 1: the filters on their own, stdin -> stdout ----------------
    for name, path in codecs.items():
        for level in (1, 5, 9):
            comp = sp.run([str(path), '-c', '-%d' % level], input=data,
                          capture_output=True, timeout=60)
            assert comp.returncode == 0 and comp.stdout, (name, level, comp.returncode, comp.stderr)
            magic = MAGIC[name]
            if magic:
                assert comp.stdout.startswith(magic), (name, comp.stdout[:8])
            back = sp.run([str(path), '-d', '-c'], input=comp.stdout,
                          capture_output=True, timeout=60)
            assert back.returncode == 0, (name, level, back.returncode, back.stderr)
            assert back.stdout == data, (name, level, len(back.stdout), len(data))
        assert data not in sp.run([str(path), '-c', '-9'], input=data,
                                  capture_output=True, timeout=60).stdout, name
        print('CODEC PASS', name, path.stat().st_size, 'bytes')

    # --- layer 2: the same formats through worker.exe ---------------------
    def invoke(req, timeout=60, extra=None):
        payload = json.dumps(req, ensure_ascii=False) + '\n'
        if extra is not None:
            payload += json.dumps(extra) + '\n'
        p = sp.run([str(worker)], input=payload.encode('utf-8'), capture_output=True,
                   env=env, timeout=timeout)
        lines = [json.loads(x) for x in p.stdout.decode('utf-8', 'replace').splitlines() if x.strip()]
        return p.returncode, lines

    def ok(req, timeout=60):
        rc, lines = invoke(req, timeout)
        assert rc == 0 and lines and lines[-1].get('done'), \
            (req.get('op'), rc, lines[-1] if lines else None)
        return lines[-1]

    src = root / 'кириллица'
    src.mkdir()
    payload = ('первый файл\n' * 500).encode('utf-8')
    (src / 'текст.txt').write_bytes(payload)
    (src / 'подкаталог').mkdir()
    (src / 'подкаталог' / 'данные.bin').write_bytes(bytes(range(256)) * 40)
    dst = root / 'archives'
    dst.mkdir()

    for suffix in ('tar.br', 'tar.lz4', 'tar.lz'):
        arc = dst / ('кириллица.' + suffix)
        ok({'op': 'add', 'paths': [str(src)], 'dest': str(dst), 'name': arc.name, 'level': 5})
        assert arc.is_file(), arc
        outer = ok({'op': 'list', 'paths': [str(arc)], 'outer': True})['items']
        assert len(outer) == 1 and outer[0]['path'].endswith('.tar'), outer
        info = ok({'op': 'list', 'paths': [str(arc)]})
        names = {x['path'] for x in info['items']}
        assert 'кириллица/текст.txt' in names, names
        ok({'op': 'test', 'paths': [str(arc)]})
        out = root / ('ex-' + suffix)
        out.mkdir()
        ok({'op': 'extract', 'paths': [str(arc)], 'dest': str(out)})
        assert (out / 'кириллица' / 'текст.txt').read_bytes() == payload, suffix
        assert (out / 'кириллица' / 'подкаталог' / 'данные.bin').read_bytes() == bytes(range(256)) * 40, suffix
        print('WORKER PASS', suffix, arc.stat().st_size, 'bytes')

    # single-file streams: brotli, lz4 and lzip without the tar layer. The worker
    # derives the member name from the archive base name ("x.br" -> "x"), so the
    # archive has to be named after the file.
    single = src / 'текст.txt'
    for suffix in ('br', 'lz4', 'lz'):
        arc = dst / (single.name + '.' + suffix)
        ok({'op': 'add', 'paths': [str(single)], 'dest': str(dst), 'name': arc.name})
        view = ok({'op': 'preview', 'paths': [str(arc)], 'members': ['текст.txt']})
        assert base64.b64decode(view['preview']) == payload, suffix
        ok({'op': 'test', 'paths': [str(arc)]})
        out = root / ('ex-file-' + suffix)
        out.mkdir()
        ok({'op': 'extract', 'paths': [str(arc)], 'dest': str(out)})
        assert (out / 'текст.txt').read_bytes() == payload, suffix
        print('WORKER PASS', suffix, arc.stat().st_size, 'bytes')
    print('WINDOWS CODECS OK')


if __name__ == '__main__':
    main()