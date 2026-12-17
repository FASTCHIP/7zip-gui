"""Real GUI folder comparison on Windows (metadata, content, recursive tree).

Uses the SEZ7_WINDOWS_TEST_HOOKS build: SEZ7_NAV / SEZ7_NAV_RIGHT open the two
panels, SEZ7_COMPARE drives the real Edit actions compareFolders,
compareContents and compareTree and reads the resulting status message / table.
"""
import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess as sp
import sys


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--exe', type=Path, required=True)
    ap.add_argument('--out', type=Path, required=True)
    ap.add_argument('--qt-bin', type=Path, required=True)
    ap.add_argument('--qt-plugins', type=Path, required=True)
    args = ap.parse_args()
    exe = args.exe.resolve()
    root = args.out.resolve()
    if root.exists():
        shutil.rmtree(root)
    left = root / 'левая'
    right = root / 'правая'
    (left / 'sub').mkdir(parents=True)
    (right / 'sub').mkdir(parents=True)
    (left / 'same.txt').write_text('same', encoding='utf-8')
    (right / 'same.txt').write_text('same', encoding='utf-8')
    (left / 'diff.txt').write_text('AAA', encoding='utf-8')
    (right / 'diff.txt').write_text('BBBB', encoding='utf-8')
    (left / 'only_left.txt').write_text('L', encoding='utf-8')
    (right / 'only_right.txt').write_text('R', encoding='utf-8')
    (left / 'sub' / 'nested.txt').write_text('111', encoding='utf-8')
    (right / 'sub' / 'nested.txt').write_text('222', encoding='utf-8')
    (right / 'sub' / 'only_tree.txt').write_text('T', encoding='utf-8')
    os.utime(left / 'same.txt', (1700000000, 1700000000))
    os.utime(right / 'same.txt', (1700000000, 1700000000))
    os.utime(left / 'diff.txt', (1700000100, 1700000100))
    os.utime(right / 'diff.txt', (1700000200, 1700000200))

    appdata = root / 'appdata'
    localappdata = root / 'localappdata'
    temp = root / 'temp'
    for d in (appdata, localappdata, temp):
        d.mkdir(parents=True)
    env = dict(os.environ)
    env['PATH'] = str(args.qt_bin.resolve()) + os.pathsep + env.get('PATH', '')
    env['QT_PLUGIN_PATH'] = str(args.qt_plugins.resolve())
    env['QT_QPA_PLATFORM'] = 'offscreen'
    env['APPDATA'] = str(appdata)
    env['LOCALAPPDATA'] = str(localappdata)
    env['TEMP'] = str(temp)
    env['TMP'] = str(temp)
    env['SEZ7_LANG'] = 'ru'
    env['SEZ7_THEME'] = 'light'
    env['SEZ7_NAV'] = str(left)
    env['SEZ7_NAV_RIGHT'] = str(right)
    env['SEZ7_JOB_MS'] = '15000'

    def run(mode):
        e = dict(env, SEZ7_COMPARE=mode)
        p = sp.run([str(exe)], env=e, capture_output=True, timeout=60)
        out = p.stdout.decode('utf-8', 'replace').splitlines()
        events = {}
        for line in out:
            fmt = re.match(r'compare\.mode=(\S+) action=(\d+) timedout=(\d+) status=(.*)', line)
            if fmt:
                events.update(mode=fmt.group(1), action=fmt.group(2), timedout=fmt.group(3),
                              status=fmt.group(4))
            elif line.startswith('compare.rows='):
                events['rows'] = line.split('=', 1)[1]
            elif line.startswith('panel.right '):
                events['right_entries'] = line.split('entries=', 1)[1].split()[0] if 'entries=' in line else ''
        assert p.returncode == 0, (mode, p.returncode, p.stderr[-300:])
        assert events.get('action') == '1' and events.get('timedout') == '0', (mode, events, out[-10:])
        return events

    meta = run('meta')
    status = meta.get('status', '')
    assert 'слева 2' in status and 'справа 2' in status, meta
    print('COMPARE META PASS:', status)

    content = run('content')
    status = content.get('status', '')
    assert 'слева 2' in status and 'справа 2' in status and 'содержимому' in status, content
    print('COMPARE CONTENT PASS:', status)

    tree = run('tree')
    assert tree.get('rows') == '5', tree
    print('COMPARE TREE PASS: rows=', tree['rows'])
    print('WINDOWS GUI COMPARE OK')


if __name__ == '__main__':
    main()
