"""Install the NSIS setup silently, verify the installed tree, then uninstall.

Checks shortcuts, the per-user uninstall registry key, a byte-for-byte compare
with the standalone tree and cleanup after the uninstaller. Does not leave the
installation behind.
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
    reg = r'Software\Microsoft\Windows\CurrentVersion\Uninstall\z-zip'
    appreg = r'Software\z-zip'
    assert not install.exists()
    assert not reg_exists(reg), 'uninstall registry key already exists'

    try:
        p = sp.run([str(setup), '/S', '/D=' + str(install)], capture_output=True, timeout=300)
        assert p.returncode == 0, (p.returncode, p.stdout[-300:], p.stderr[-300:])
        assert (install / 'bin' / 'z-zip.exe').is_file()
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
        ctx_file = r'Software\Classes\*\shell\Z-ZIP'
        ctx_dir = r'Software\Classes\Directory\shell\Z-ZIP'
        ctx_bg = r'Software\Classes\Directory\Background\shell\Z-ZIP'
        ctx_drive = r'Software\Classes\Drive\shell\Z-ZIP'
        for key in (ctx_file, ctx_dir, ctx_bg, ctx_drive):
            assert reg_exists(key), 'context menu key missing: ' + key
        labels = {
            'add': ('Add to archive…', 'Добавить к архиву…'),
            'add-7z': ('Quick compress to 7z', 'Быстро сжать в 7z'),
            'add-zip': ('Quick compress to ZIP', 'Быстро сжать в ZIP'),
            'add-volume': ('Split archive into volumes…', 'Создать многотомный архив…'),
            'split': ('Split file without compression…', 'Разделить файл без сжатия…'),
            'combine': ('Combine parts (.001)…', 'Объединить части (.001)…'),
            'extract-here': ('Extract here', 'Распаковать здесь'),
            'extract-folder': ('Extract to subfolder', 'Распаковать в подпапку'),
            'extract-to': ('Extract to…', 'Распаковать в…'),
            'test': ('Test', 'Тестировать'),
            'open': ('Open in Z-ZIP', 'Открыть в Z-ZIP'),
        }
        for verb, expected_labels in labels.items():
            command = reg_value(ctx_file + '\\shell\\' + verb + '\\command')
            assert command.startswith('"' + str(install / 'bin' / 'z-zip.exe') + '"'), command
            assert (' ' + verb + ' ') in command, command
            label = reg_value(ctx_file + '\\shell\\' + verb, 'MUIVerb')
            assert label in expected_labels, (verb, repr(label))
        assert reg_value(ctx_bg + '\\shell\\open\\command').endswith('" open')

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
    for key in (r'Software\Classes\*\shell\Z-ZIP', r'Software\Classes\Directory\shell\Z-ZIP',
                r'Software\Classes\Directory\Background\shell\Z-ZIP',
                r'Software\Classes\Drive\shell\Z-ZIP'):
        assert not reg_exists(key), 'uninstaller left context menu key: ' + key
    print('UNINSTALL PASS')
    print('WINDOWS INSTALLER OK')


if __name__ == '__main__':
    main()
