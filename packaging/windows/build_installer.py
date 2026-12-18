"""Build the per-user Windows x64 installer from the standalone tree with NSIS.

Usage:
    python packaging/windows/build_installer.py --standalone <tree> --out <setup.exe>
        [--nsis <makensis.exe>] [--version 1.4.0] [--icon deploy/archive.ico]

NSIS 3 is a build-time tool only (portable nsis-3.10.zip is enough); nothing is
installed into the system.
"""
import argparse
from pathlib import Path
import re
import shutil
import subprocess
import sys


def find_makensis(hint, standalone, repo):
    if hint:
        path = Path(hint)
        if path.is_dir():
            path = path / 'makensis.exe'
        if not path.is_file():
            raise SystemExit('Missing makensis: %s' % path)
        return path
    candidates = [shutil.which('makensis'), shutil.which('makensis.exe')]
    candidates += [str(p) for p in sorted(
        standalone.parent.glob('tools/nsis/*/makensis.exe'), reverse=True)]
    candidates += [str(repo / 'tools/nsis/nsis-3.10/makensis.exe')]
    for candidate in candidates:
        if candidate and Path(candidate).is_file():
            return Path(candidate)
    raise SystemExit('makensis.exe not found; pass --nsis <path to makensis.exe>')


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--standalone', type=Path, required=True)
    ap.add_argument('--out', type=Path, required=True)
    ap.add_argument('--nsis', type=Path)
    ap.add_argument('--version')
    ap.add_argument('--icon', type=Path)
    args = ap.parse_args()
    repo = Path(__file__).resolve().parents[2]
    standalone = args.standalone.resolve()
    out = args.out.resolve()
    if not (standalone / 'bin' / 'z-zip.exe').is_file():
        raise SystemExit('Not a standalone tree: %s' % standalone)
    if not (standalone / 'share' / 'z-zip' / 'fonts').is_dir():
        raise SystemExit('Standalone tree has no fonts/licenses: %s' % standalone)
    version = args.version
    if not version:
        text = (repo / 'CMakeLists.txt').read_text(encoding='utf-8')
        m = re.search(r'project\s*\(\s*z-zip\s+VERSION\s+([0-9]+\.[0-9]+\.[0-9]+)', text)
        if not m:
            raise SystemExit('Cannot read project version from CMakeLists.txt')
        version = m.group(1)
    version4 = '.'.join(version.split('.')[:3] + ['0']) if version.count('.') == 2 else version
    icon = (args.icon or repo / 'deploy' / 'archive.ico').resolve()
    if not icon.is_file():
        raise SystemExit('Missing installer icon: %s' % icon)
    makensis = find_makensis(args.nsis, standalone, repo)
    out.parent.mkdir(parents=True, exist_ok=True)
    if out.exists():
        out.unlink()
    script = repo / 'packaging' / 'windows' / 'installer.nsi'
    cmd = [str(makensis), '/V2', '/INPUTCHARSET', 'UTF8',
           '/DVERSION=' + version, '/DVERSION4=' + version4,
           '/DSTAGE=' + str(standalone), '/DOUTFILE=' + str(out),
           '/DICON=' + str(icon), str(script)]
    proc = subprocess.run(cmd, capture_output=True, text=True, timeout=900)
    sys.stdout.write(proc.stdout)
    sys.stderr.write(proc.stderr)
    if proc.returncode or not out.is_file():
        raise SystemExit('makensis failed (rc=%d)' % proc.returncode)
    size = out.stat().st_size
    print('INSTALLER OK: %s (%d bytes)' % (out, size))
    return 0


if __name__ == '__main__':
    sys.exit(main())
