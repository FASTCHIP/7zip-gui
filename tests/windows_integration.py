"""Explorer context-menu registration through the GUI's integration helper."""
import argparse
import os
from pathlib import Path
import subprocess as sp
import winreg

CLSID = '{6E2B7C54-3A1D-4F8B-9C21-7D5E2A9B4C10}'
CLSID_KEY = os.path.join('Software', 'Classes', 'CLSID', CLSID)
HANDLERS = tuple(
    os.path.join('Software', 'Classes', ctx, 'shellex', 'ContextMenuHandlers', 'Z-ZIP')
    for ctx in ('*', 'Directory', os.path.join('Directory', 'Background'), 'Drive'))
LEGACY = tuple(
    os.path.join('Software', 'Classes', ctx, 'shell', 'Z-ZIP')
    for ctx in ('*', 'Directory', os.path.join('Directory', 'Background'), 'Drive'))
INPROC = os.path.join(CLSID_KEY, 'InprocServer32')


def exists(key):
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, key):
            return True
    except FileNotFoundError:
        return False


def value(key, name=''):
    with winreg.OpenKey(winreg.HKEY_CURRENT_USER, key) as handle:
        return winreg.QueryValueEx(handle, name)[0]


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--exe', type=Path, required=True)
    ap.add_argument('--qt-bin', type=Path, required=True)
    ap.add_argument('--out', type=Path, required=True)
    args = ap.parse_args()
    exe = args.exe.resolve()
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ)
    env['PATH'] = str(args.qt_bin.resolve()) + ';' + env.get('PATH', '')
    env['QT_QPA_PLATFORM'] = 'offscreen'
    env['HOME'] = str(out)
    env['APPDATA'] = str(out)
    env['LOCALAPPDATA'] = str(out)

    def run(action):
        p = sp.run([str(exe)], env=dict(env, SEZ7_INTEGRATION=action),
                   capture_output=True, text=True, timeout=40)
        assert p.returncode == 0, (action, p.returncode, p.stderr[-300:])
        line = next((l for l in p.stdout.splitlines() if l.startswith('integration.action=')), '')
        assert line, (action, p.stdout[-300:])
        return line

    try:
        print(run('disable'))
        line = run('enable')
        assert 'ok=1 enabled=1' in line, line
        dll = exe.parent / 'z-zip-shell.dll'
        assert dll.is_file(), dll
        assert exists(CLSID_KEY)
        assert value(CLSID_KEY, '') == 'Z-ZIP Shell Extension'
        assert value(INPROC) == str(dll)
        assert value(INPROC, 'ThreadingModel') == 'Apartment'
        for handler in HANDLERS:
            assert exists(handler), handler
            assert value(handler) == CLSID, handler
        for legacy in LEGACY:
            assert not exists(legacy), legacy
        print('ENABLE PASS:', line)
    finally:
        line = run('disable')
        assert 'ok=1 enabled=0' in line, line
    for key in HANDLERS + (CLSID_KEY,):
        assert not exists(key), 'context menu key left behind: ' + key
    print('DISABLE PASS')
    print('WINDOWS CONTEXT MENU OK')


if __name__ == '__main__':
    main()
