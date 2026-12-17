"""Explorer context-menu registration through the GUI's integration helper."""
import argparse
import os
from pathlib import Path
import subprocess as sp
import winreg

ROOTS = (r'Software\Classes\*\shell\Z-ZIP',
         r'Software\Classes\Directory\shell\Z-ZIP',
         r'Software\Classes\Directory\Background\shell\Z-ZIP',
         r'Software\Classes\Drive\shell\Z-ZIP')
VERBS = ('add', 'add-7z', 'add-zip', 'add-volume', 'split', 'combine',
         'extract-here', 'extract-folder', 'extract-to', 'test', 'open')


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
        for root in ROOTS:
            assert exists(root), root
            assert value(root, 'MUIVerb') == 'Z-ZIP'
        assert value(ROOTS[0], 'Icon') == str(exe).replace('/', '\\') or \
               value(ROOTS[0], 'Icon') == str(exe)
        for verb in VERBS:
            command = value(ROOTS[0] + r'\shell' + '\\' + verb + r'\command')
            assert command.startswith('"' + str(exe) + '" ' + verb + ' '), command
            assert value(ROOTS[0] + r'\shell' + '\\' + verb, 'MUIVerb'), verb
        assert value(ROOTS[2] + r'\shell\open\command').endswith('" open')
        print('ENABLE PASS:', line)
    finally:
        line = run('disable')
        assert 'ok=1 enabled=0' in line, line
    for root in ROOTS:
        assert not exists(root), 'context menu key left behind: ' + root
    print('DISABLE PASS')
    print('WINDOWS CONTEXT MENU OK')


if __name__ == '__main__':
    main()
