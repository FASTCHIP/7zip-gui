"""Context-menu CLI verbs must accept Unicode (Cyrillic) Windows paths."""
import argparse
import os
from pathlib import Path
import subprocess as sp
import zipfile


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
    env['SEZ7_LANG'] = 'ru'
    env['HOME'] = str(out)
    env['APPDATA'] = str(out)
    env['LOCALAPPDATA'] = str(out)

    folder = out / 'Оригинальные образы [Ru]'
    folder.mkdir(exist_ok=True)
    archive = folder / 'образец [1].zip'
    with zipfile.ZipFile(archive, 'w') as zf:
        zf.writestr('файл.txt', 'привет')

    p = sp.run([str(args.exe.resolve()), 'open', str(folder)], env=env,
               capture_output=True, text=True, encoding='utf-8', errors='replace', timeout=30)
    assert p.returncode == 0, (p.returncode, p.stderr[-300:])
    assert 'Оригинальные образы [Ru]' in p.stdout, p.stdout[:500]
    print('FOLDER ARG PASS')

    p = sp.run([str(args.exe.resolve()), str(archive)], env=env,
               capture_output=True, text=True, encoding='utf-8', errors='replace', timeout=30)
    assert p.returncode == 0, (p.returncode, p.stderr[-300:])
    print('ARCHIVE ARG PASS')
    print('WINDOWS UNICODE CLI OK')


if __name__ == '__main__':
    main()
