"""Verify persisted Classic/Modern/Professional UI profiles on Windows.

Runs the test-hook Windows build offscreen for each profile and theme, checks
that the persisted ui/profile value is applied at startup, and compares the
rendered screenshots. The user's z-zip.ini is backed up and restored.
"""
import argparse
import hashlib
import os
from pathlib import Path
import subprocess as sp


def require(ok, message):
    if not ok:
        raise SystemExit(message)


def png_ok(path):
    data = path.read_bytes()
    return data[:8] == b'\x89PNG\r\n\x1a\n' and data[12:16] == b'IHDR'


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--exe', type=Path, required=True)
    ap.add_argument('--out', type=Path, required=True)
    ap.add_argument('--qt-bin', type=Path, required=True)
    ap.add_argument('--qt-plugins', type=Path, required=True)
    args = ap.parse_args()
    root = args.out.resolve()
    root.mkdir(parents=True, exist_ok=True)
    exe = args.exe.resolve()
    require(exe.is_file(), f'Missing GUI executable: {exe}')
    sub = root / 'home' / 'sub'
    sub.mkdir(parents=True, exist_ok=True)

    config = Path(os.environ['APPDATA']) / 'z-zip' / 'z-zip.ini'
    backup = config.read_bytes() if config.is_file() else None
    created_dir = not config.parent.exists()

    def run(profile, theme, expected=None):
        expected = expected or profile
        config.parent.mkdir(parents=True, exist_ok=True)
        config.write_text(f'[ui]\nprofile={profile}\n', encoding='utf-8')
        shot = root / f'{theme}-{expected}.png'
        if shot.exists():
            shot.unlink()
        env = dict(os.environ,
                   PATH=str(args.qt_bin.resolve()) + os.pathsep + os.environ['PATH'],
                   QT_PLUGIN_PATH=str(args.qt_plugins.resolve()),
                   QT_QPA_PLATFORM='offscreen',
                   SEZ7_THEME=theme, SEZ7_LANG='ru', SEZ7_NAV=str(sub),
                   SEZ7_DUMP='1', SEZ7_SHOT=str(shot), SEZ7_HOOK_DELAY_MS='300')
        proc = sp.run([str(exe)], cwd=str(exe.parent), env=env,
                      capture_output=True, timeout=45)
        text = (proc.stdout + proc.stderr).decode('utf-8', 'replace').replace('\r', '')
        require(proc.returncode == 0,
                f'{profile}/{theme} rc={proc.returncode}: {text[:300]}')
        require(f'uiProfile={expected}\n' in text and
                f'uiProfileSetting={expected}\n' in text,
                f'{profile}/{theme} profile not applied: {text[:300]}')
        require(shot.is_file() and png_ok(shot),
                f'{profile}/{theme} screenshot missing or invalid: {shot}')
        return hashlib.sha256(shot.read_bytes()).hexdigest()

    try:
        for theme in ('light', 'dark'):
            hashes = {}
            for profile in ('classic', 'modern', 'professional'):
                hashes[profile] = run(profile, theme)
                print(theme, profile, 'PASS', hashes[profile][:12])
            require(len(set(hashes.values())) == 3,
                    f'{theme}: profiles render identically: {hashes}')
        run('bogus', 'light', expected='classic')
        print('fallback to classic PASS')
    finally:
        if backup is not None:
            config.parent.mkdir(parents=True, exist_ok=True)
            config.write_bytes(backup)
        else:
            if config.exists():
                config.unlink()
            if created_dir:
                try:
                    config.parent.rmdir()
                except OSError:
                    pass
    print('WINDOWS UI PROFILES OK')


if __name__ == '__main__':
    main()
