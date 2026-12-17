"""Drive-root switching and path chooser checks for the Windows GUI."""
import argparse
import os
from pathlib import Path
import re
import subprocess as sp


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--exe', type=Path, required=True)
    ap.add_argument('--qt-bin', type=Path, required=True)
    ap.add_argument('--out', type=Path, required=True)
    args = ap.parse_args()
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ)
    env['PATH'] = str(args.qt_bin.resolve()) + ';' + env.get('PATH', '')
    env['QT_QPA_PLATFORM'] = 'offscreen'
    env['SEZ7_DUMP'] = '1'
    env['SEZ7_CHOICES'] = '1'
    env['SEZ7_LANG'] = 'ru'
    env['HOME'] = str(out)
    env['APPDATA'] = str(out)
    env['LOCALAPPDATA'] = str(out)

    p = sp.run([str(args.exe.resolve())], env=dict(env, SEZ7_NAV='D:', SEZ7_NAV_RIGHT='E:/'),
               capture_output=True, text=True, timeout=40)
    assert p.returncode == 0, (p.returncode, p.stderr[-300:])
    lines = p.stdout.splitlines()
    nav = next((l for l in lines if l.startswith('nav=D:')), '')
    assert nav and 'path=D:/' in nav and 'entries=0' not in nav, nav
    right = next((l for l in lines if l.startswith('panel.right ')), '')
    assert 'path=E:/' in right, right
    choices_line = next((l for l in lines if l.startswith('choices.left=')), '')
    assert choices_line, 'no choices dumped'
    choices = choices_line.split('=', 1)[1].split('|')
    drives = [c for c in choices if re.fullmatch(r'[A-Za-z]:\\', c)]
    assert len(drives) >= 2 and any(c.upper().startswith('D:') for c in drives), choices
    assert any(c.upper().startswith('E:') for c in drives), choices
    print('DRIVES PASS:', ', '.join(drives))

    pick = next((c for c in drives if not c.upper().startswith('D:')), None)
    assert pick
    p = sp.run([str(args.exe.resolve())],
               env=dict(env, SEZ7_NAV='D:', SEZ7_PICK_DRIVE=pick),
               capture_output=True, text=True, timeout=40)
    assert p.returncode == 0, (p.returncode, p.stderr[-300:])
    line = next((l for l in p.stdout.splitlines() if l.startswith('pick=')), '')
    assert ('index=' in line and 'index=-1' not in line) and \
           ('path=' + pick[0].upper() + ':/' in line) and 'entries=0' not in line, line
    print('CHOOSE PASS:', line)

    p = sp.run([str(args.exe.resolve())],
               env=dict(env, SEZ7_NAV='D:/', SEZ7_UP='1'),
               capture_output=True, text=True, timeout=40)
    assert p.returncode == 0, (p.returncode, p.stderr[-300:])
    up = next((l for l in p.stdout.splitlines() if l.startswith('up.path=')), '')
    assert 'up.path=D:/' in up and 'entries=0' not in up, up
    print('ROOT UP PASS:', up)
    print('WINDOWS DRIVE NAV OK')


if __name__ == '__main__':
    main()
