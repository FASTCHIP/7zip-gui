"""Install the NSIS setup silently, verify the installed tree, then uninstall.

Checks shortcuts, the per-user uninstall registry key, the Explorer shell
handler registration, a byte-for-byte compare with the standalone tree and
cleanup after the uninstaller. Does not leave the installation behind.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess as sp
import time
import winreg


def sha(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def reg_exists(key):
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, key):
            return True
    except FileNotFoundError:
        return False


def reg_value(key, name=''):
    with winreg.OpenKey(winreg.HKEY_CURRENT_USER, key) as handle:
        value, _kind = winreg.QueryValueEx(handle, name)
        return value


CLSID = '{6E2B7C54-3A1D-4F8B-9C21-7D5E2A9B4C10}'
CLSID_KEY = os.path.join('Software', 'Classes', 'CLSID', CLSID)
INPROC = os.path.join(CLSID_KEY, 'InprocServer32')
HANDLERS = tuple(
    os.path.join('Software', 'Classes', ctx, 'shellex', 'ContextMenuHandlers', 'Z-ZIP')
    for ctx in ('*', 'Directory', os.path.join('Directory', 'Background'), 'Drive'))
LEGACY = tuple(
    os.path.join('Software', 'Classes', ctx, 'shell', 'Z-ZIP')
    for ctx in ('*', 'Directory', os.path.join('Directory', 'Background'), 'Drive'))


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--setup', type=Path, required=True)
    ap.add_argument('--standalone', type=Path, required=True)
    ap.add_argument('--out', type=Path, required=True)
    ap.add_argument('--qt-bin', type=Path, required=True)
    ap.add_argument('--no-uninstall', action='store_true')
    args = ap.parse_args()
    setup = args.setup.resolve()
    standalone = args.standalone.resolve()
    root = args.out.resolve()
    if root.exists():
        shutil.rmtree(root)
    root.mkdir(parents=True)
    install = root / 'installed'
    user = Path(os.environ['USERPROFILE'])
    desktop = user / 'Desktop' / 'Z-ZIP.lnk'
    start = Path(os.environ['APPDATA']) / 'Microsoft' / 'Windows' / 'Start Menu' / 'Programs' / 'Z-ZIP'
    reg = os.path.join('Software', 'Microsoft', 'Windows', 'CurrentVersion', 'Uninstall', 'z-zip')
    appreg = os.path.join('Software', 'z-zip')
    assert not install.exists()
    assert not reg_exists(reg), 'uninstall registry key already exists'

    try:
        p = sp.run([str(setup), '/S', '/D=' + str(install)], capture_output=True, timeout=300)
        assert p.returncode == 0, (p.returncode, p.stdout[-300:], p.stderr[-300:])
        assert (install / 'bin' / 'z-zip.exe').is_file()
        shell_dll = install / 'bin' / 'z-zip-shell.dll'
        assert shell_dll.is_file(), 'shell extension DLL missing'
        assert (install / 'bin' / 'vcruntime140.dll').is_file()
        assert (install / 'bin' / 'msvcp140.dll').is_file()
        assert (install / 'bin' / 'ucrtbase.dll').is_file()
        assert (install / 'share' / 'z-zip' / 'fonts' / 'DejaVuSans.ttf').is_file()
        assert (install / 'share' / 'z-zip' / 'help-ru.txt').is_file()
        assert (install / 'share' / 'z-zip' / 'licenses' / 'qtbase' / 'LICENSE.LGPL3').is_file()
        assert (install / 'share' / 'icons' / 'z-zip.ico').is_file()
        assert (install / 'uninstall.exe').is_file()
        assert desktop.is_file() and (start / 'Z-ZIP.lnk').is_file(), 'shortcuts missing'
        assert reg_exists(reg) and reg_exists(appreg), 'uninstall registry keys missing'
        assert reg_exists(CLSID_KEY) and reg_exists(INPROC), 'shell extension CLSID missing'
        assert reg_value(INPROC) == str(shell_dll)
        assert reg_value(INPROC, 'ThreadingModel') == 'Apartment'
        for handler in HANDLERS:
            assert reg_exists(handler), 'context menu handler missing: ' + handler
            assert reg_value(handler) == CLSID, handler
        for legacy in LEGACY:
            assert not reg_exists(legacy), 'legacy static menu key left: ' + legacy

        installed = {p.relative_to(install).as_posix(): p for p in install.rglob('*') if p.is_file()}
        expected = {p.relative_to(standalone).as_posix(): p for p in standalone.rglob('*') if p.is_file()}
        missing = sorted(set(expected) - set(installed))
        assert not missing, ('missing installed files', missing[:5])
        mismatch = [rel for rel, path in expected.items() if sha(path) != sha(installed[rel])]
        assert not mismatch, ('installed content mismatch', mismatch[:5])
        assert 'uninstall.exe' in installed, 'uninstaller missing from installed tree'

        # The installed worker runs with only Windows on PATH (VC runtime is local).
        sample = root / 'sample.txt'
        sample.write_text('проверка', encoding='utf-8')
        env = {'SystemRoot': os.environ['SystemRoot'], 'WINDIR': os.environ['WINDIR'],
               'PATH': r'C:\Windows\System32;C:\Windows', 'TEMP': str(root), 'TMP': str(root),
               'APPDATA': str(root), 'LOCALAPPDATA': str(root)}
        req = json.dumps({'op': 'add', 'paths': [str(sample)], 'dest': str(root), 'name': 'check.zip'},
                         ensure_ascii=False) + '\n'
        w = sp.run([str(install / 'bin' / 'worker.exe')], input=req.encode(), capture_output=True,
                   env=env, timeout=60)
        assert w.returncode == 0 and b'"done":true' in w.stdout, w.stdout[-300:]
        assert (root / 'check.zip').is_file()
        print('INSTALL PASS: %d files, shortcuts, registry, standalone content' % len(installed))
    finally:
        uninstall = install / 'uninstall.exe'
        if args.no_uninstall:
            print('LEAVE INSTALLED:', install)
        else:
            if uninstall.is_file():
                u = sp.run([str(uninstall), '/S'], capture_output=True, timeout=180)
                print('uninstall rc', u.returncode)
            for _ in range(60):
                if not install.exists():
                    break
                time.sleep(0.5)
            if install.exists():
                shutil.rmtree(install, ignore_errors=True)
            for path in (desktop, start / 'Z-ZIP.lnk', start / 'Uninstall.lnk'):
                if path.exists():
                    path.unlink()
            if start.exists():
                try:
                    start.rmdir()
                except OSError:
                    pass
            for key in (reg, appreg):
                if reg_exists(key):
                    winreg.DeleteKey(winreg.HKEY_CURRENT_USER, key)

    if args.no_uninstall:
        return 0
    assert not install.exists(), 'uninstaller left the install directory'
    assert not desktop.exists() and not start.exists(), 'uninstaller left shortcuts'
    assert not reg_exists(reg) and not reg_exists(appreg), 'uninstaller left registry keys'
    for key in HANDLERS + (CLSID_KEY,):
        assert not reg_exists(key), 'uninstaller left context menu key: ' + key
    print('UNINSTALL PASS')
    print('WINDOWS INSTALLER OK')


if __name__ == '__main__':
    main()
