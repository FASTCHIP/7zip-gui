"""Smoke-test the private Windows x64 binaries built from the project archive."""
import ctypes as ct
import hashlib
import os
from pathlib import Path
import struct
import subprocess as sp
import sys
import tempfile
import zipfile


def require(ok, message):
    if not ok:
        raise SystemExit(message)


def digest(file):
    with file.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def check_arch(file):
    require(file.is_file(), f'Missing private binary: {file}')
    with file.open('rb') as stream:
        require(stream.read(2) == b'MZ', f'Not an executable: {file}')
        stream.seek(60)
        stream.seek(int.from_bytes(stream.read(4), 'little'))
        require(stream.read(6) == b'PE\x00\x00\x64\x86', f'Not AMD64: {file}')


def formats(file):
    # The stand-alone CLI has built-in codecs. Exercise the DLL independently.
    lib = ct.WinDLL(str(file), winmode=0x800)  # dependencies from System32 only
    for name in ('GetNumberOfFormats', 'GetHandlerProperty2', 'CreateObject', 'GetHashers'):
        require(hasattr(lib, name), f'Missing engine function: {name}')
    count = ct.c_uint32()
    query = lib.GetNumberOfFormats
    query.argtypes = [ct.POINTER(ct.c_uint32)]
    query.restype = ct.c_long
    require(query(ct.byref(count)) == 0 and count.value > 0, 'DLL format query failed')
    print('Private 7z.dll (x64), registered formats:', count.value)


def verify(folder):
    require(os.name == 'nt' and struct.calcsize('P') == 8, 'Use 64-bit Python on Windows')
    cli, dll = folder / '7zz.exe', folder / '7z.dll'
    for binary in (cli, dll):
        check_arch(binary)
    formats(dll)
    with tempfile.TemporaryDirectory(prefix='win64 smoke ', dir=folder.parent) as tmp:
        root = Path(tmp)
        env = dict(os.environ, PATH=str(Path(os.environ['SystemRoot'])/'System32'), TEMP=tmp, TMP=tmp)
        def run(*args):
            child = sp.run([cli, '-sccUTF-8', '-bsp0', *args], cwd=root, env=env,
                           stdin=sp.DEVNULL, capture_output=True, timeout=60)
            require(child.returncode == 0, child.stderr.decode('utf-8', 'replace')[:400] or '7zz failed')
            return child.stdout.decode('utf-8')
        require('26.06' in run('i'), 'Unexpected 7zz version')
        src = root / 'Набор данных'
        (src / 'Папка').mkdir(parents=True)
        (src / 'Папка' / 'отчёт 01.txt').write_bytes('Сверка ✓\r\n'.encode())
        (src / 'zero').touch()
        (src / 'binary.bin').write_bytes(bytes(range(256)) * 4097)
        def snapshot(path):
            return {p.relative_to(path).as_posix():digest(p) for p in path.rglob('*') if p.is_file()}
        expected = snapshot(src)
        for fmt in ('zip', '7z'):
            archive = root / ('Архив 01.' + fmt)
            run('a', '-t'+fmt, '--', archive.name, src.name)
            run('t', '--', archive.name)
            listing = run('l', '-slt', '--', archive.name)
            require('отчёт 01.txt' in listing, 'Unicode listing failed')
            if fmt == 'zip':
                with zipfile.ZipFile(archive) as z:
                    require(z.testzip() is None, 'Independent ZIP CRC failed')
                    contents = {i.filename[len(src.name)+1:]:hashlib.sha256(z.read(i)).hexdigest()
                                for i in z.infolist() if not i.is_dir()}
                    require(contents == expected, 'Independent ZIP mismatch')
            dest = root / ('Вывод '+fmt)
            run('x', '-aos', '-o'+str(dest), '--', archive.name)
            require(snapshot(dest/src.name) == expected, 'Extracted content differs')
            keep = dest/src.name/'zero'
            keep.write_bytes(b'preserve')
            run('x', '-aos', '-o'+str(dest), '--', archive.name)
            require(keep.read_bytes()==b'preserve' and snapshot(src)==expected, 'Overwrite detected')
            print(fmt, 'PASS: create/list/test/extract,', len(expected), 'SHA-256 matches, skip existing')
    for binary in (cli, dll):
        print(digest(binary), binary.name)


if __name__ == '__main__':
    verify(Path(sys.argv[1]).resolve())
