"""Isolated RPM upgrade test: old 7zip-gui (0.3.0) -> z-zip (1.5.0).

Installs the old and new RPMs into a private rpm --root directory, never the
running system, then verifies that the upgrade removes the old 7zip-gui files
and desktop entry, records only z-zip in the root's rpmdb, and installs the
z-zip/Z-ZIP binary, worker and desktop entry.

Run on the RED OS VM (root or passwordless sudo required for rpm --root):

    python3 tests/rpm_upgrade.py \
        --old ~/audit7.gTNkYt/rpm/RPMS/x86_64/7zip-gui-0.3.0-1.red80.x86_64.rpm \
        --new /tmp/z-zip-1.5.0-1.red80.x86_64.rpm

The script is Linux-only and is not registered in CTest because it needs rpm
and root privileges.
"""
import argparse
import os
from pathlib import Path
import shutil
import subprocess as sp
import sys
import tempfile


def die(message):
    print('RPM UPGRADE FAILED: ' + message)
    raise SystemExit(1)


def run(argv, timeout=180, check=True):
    proc = sp.run(argv, capture_output=True, text=True, timeout=timeout)
    if check and proc.returncode != 0:
        die('%s -> rc=%d\n%s\n%s' % (' '.join(argv), proc.returncode,
                                     proc.stdout.strip(), proc.stderr.strip()))
    return proc


def qf(rpm, path, fmt):
    return run([rpm, '-qp', '--qf', fmt, str(path)]).stdout.strip()


def files_of(rpm, path):
    proc = run([rpm, '-qpl', str(path)])
    return [line.strip() for line in proc.stdout.splitlines() if line.strip()]


def install_info(rpm, root, prefix):
    proc = run(prefix + [rpm, '--root', str(root), '-qa', '--qf',
                         '%{NAME} %{VERSION}-%{RELEASE}\n'])
    out = [line.strip() for line in proc.stdout.splitlines() if line.strip()]
    return sorted(out)


def parse_desktop(path):
    entries = {}
    for line in Path(path).read_text(encoding='utf-8').splitlines():
        if '=' in line and not line.lstrip().startswith('#'):
            key, value = line.split('=', 1)
            entries[key.strip()] = value.strip()
    return entries


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--old', type=Path, required=True, help='old 7zip-gui RPM')
    parser.add_argument('--new', type=Path, required=True, help='new z-zip RPM')
    parser.add_argument('--rpm', default='rpm', help='rpm binary (default: rpm)')
    parser.add_argument('--work-root', type=Path, default=Path('/var/tmp'),
                        help='parent directory for the isolated rpm root')
    parser.add_argument('--keep', action='store_true', help='keep the isolated root')
    args = parser.parse_args()

    if not sys.platform.startswith('linux'):
        print('SKIP: rpm upgrade test requires Linux with rpm (host is %s)' % sys.platform)
        return 77
    for label, path in (('old', args.old), ('new', args.new)):
        if not path.is_file():
            die('%s RPM not found: %s' % (label, path))
    if shutil.which(args.rpm) is None:
        print('SKIP: rpm binary not found: %s' % args.rpm)
        return 77

    prefix = []
    if os.geteuid() != 0:
        if shutil.which('sudo') is None or sp.run(['sudo', '-n', 'true'],
                                                    capture_output=True).returncode != 0:
            die('needs root or passwordless sudo for rpm --root')
        prefix = ['sudo', '-n']

    old_name = qf(args.rpm, args.old, '%{NAME}')
    old_evr = qf(args.rpm, args.old, '%{VERSION}-%{RELEASE}')
    new_name = qf(args.rpm, args.new, '%{NAME}')
    new_evr = qf(args.rpm, args.new, '%{VERSION}-%{RELEASE}')
    print('old=%s-%s new=%s-%s' % (old_name, old_evr, new_name, new_evr))
    if old_name != '7zip-gui':
        die('--old is not a 7zip-gui package: %s' % old_name)
    if new_name != 'z-zip':
        die('--new is not a z-zip package: %s' % new_name)

    old_files = files_of(args.rpm, args.old)
    new_files = files_of(args.rpm, args.new)
    new_set = set(new_files)
    old_desktops = [f for f in old_files if f.startswith('/usr/share/applications/')
                    and f.endswith('.desktop')]
    new_desktops = [f for f in new_files if f.startswith('/usr/share/applications/')
                    and f.endswith('.desktop')]
    if not old_desktops or not new_desktops:
        die('desktop entries not found in RPM file lists')
    if '/usr/bin/' + old_name not in old_files:
        die('old binary /usr/bin/%s not in old package' % old_name)
    if '/usr/bin/' + new_name not in new_files:
        die('new binary /usr/bin/%s not in new package' % new_name)

    args.work_root.mkdir(parents=True, exist_ok=True)
    root = Path(tempfile.mkdtemp(prefix='z-zip-rpm-upgrade-', dir=str(args.work_root)))
    try:
        # 1. Install the old package into an isolated root (--nodeps: the root
        # has no system libraries, only the rpmdb and unpacked files).
        run(prefix + [args.rpm, '--root', str(root), '-ivh', '--nodeps', str(args.old)])
        installed = install_info(args.rpm, root, prefix)
        if installed != ['%s %s' % (old_name, old_evr)]:
            die('unexpected rpmdb after old install: %r' % installed)
        for path in old_files:
            full = root / path.lstrip('/')
            if path.endswith('/'):
                if not full.is_dir():
                    die('old directory missing after install: %s' % path)
            elif not full.exists() and not full.is_symlink():
                die('old file missing after install: %s' % path)
        old_desktop_files = [(root / f.lstrip('/')) for f in old_desktops]
        for desktop in old_desktop_files:
            entries = parse_desktop(desktop)
            if old_name not in entries.get('Name', '') + ' ' + entries.get('Exec', '') \
                    and '7-Zip' not in entries.get('Name', ''):
                die('old desktop does not identify 7zip-gui: %r' % entries)
            if entries.get('Name') == 'Z-ZIP':
                die('old desktop unexpectedly uses the new Z-ZIP name')
        print('STAGE install-old: %d files, desktop=%s Name=%s' %
              (len(old_files), old_desktops,
               parse_desktop(old_desktop_files[0]).get('Name')))

        # 2. Upgrade to z-zip in the same root; Obsoletes: 7zip-gui must make
        # rpm remove the old package in one transaction.
        run(prefix + [args.rpm, '--root', str(root), '-Uvh', '--nodeps', str(args.new)])
        installed = install_info(args.rpm, root, prefix)
        expected = ['%s %s' % (new_name, new_evr)]
        if installed != expected:
            die('rpmdb after upgrade is %r, expected %r' % (installed, expected))
        if any(line.startswith(old_name + ' ') for line in installed):
            die('old package still recorded in rpmdb: %r' % installed)
        provided = run(prefix + [args.rpm, '--root', str(root), '-q',
                                 '--whatprovides', old_name], check=False)
        if provided.returncode != 0 or new_name not in provided.stdout:
            die('z-zip does not provide %s in the root rpmdb: rc=%d out=%r' %
                (old_name, provided.returncode, provided.stdout.strip()))
        print('STAGE upgrade: rpmdb=%s provides=%s -> %s' %
              (installed, old_name, provided.stdout.strip()))

        # 3. Old regular files and desktop entries must be gone; empty
        # directories left by the old package are reported separately.
        old_only = [f for f in old_files if f not in new_set]
        leftovers = []
        for path in old_only:
            full = root / path.lstrip('/')
            if path.endswith('/'):
                if full.exists() and any(full.iterdir()):
                    die('old directory still populated: %s' % path)
            elif full.exists() or full.is_symlink():
                leftovers.append(path)
        if leftovers:
            die('old files survived the upgrade: %r' % leftovers[:10])
        for desktop in old_desktops:
            if (root / desktop.lstrip('/')).exists():
                die('old desktop entry survived: %s' % desktop)
        # The old package did not own /usr/share/7zip-gui itself; rpm can leave
        # that now-empty directory behind. Report it, but fail only if populated.
        stale_dirs = set()
        for path in old_only:
            parts = Path(path).parts
            if len(parts) > 4 and parts[1:3] == ('usr', 'share') and parts[3] == old_name:
                parent = root.joinpath(*parts[1:4])
                if parent.exists() and parent.is_dir() and not any(parent.iterdir()):
                    stale_dirs.add('/' + '/'.join(parts[1:4]))
        stale_dirs = sorted(stale_dirs)
        print('STAGE remove-old: old-only files=%d removed, stale empty dirs=%r' %
              (len(old_only), stale_dirs))

        # 4. New package files must all exist and the desktop entry must
        # identify Z-ZIP and launch z-zip.
        missing = [f for f in new_files
                   if not f.endswith('/') and not (root / f.lstrip('/')).exists()
                   and not (root / f.lstrip('/')).is_symlink()]
        if missing:
            die('new package files missing after upgrade: %r' % missing[:10])
        new_desktop = root / new_desktops[0].lstrip('/')
        if not new_desktop.is_file():
            die('new desktop entry missing: %s' % new_desktops[0])
        entries = parse_desktop(new_desktop)
        if entries.get('Name') != 'Z-ZIP':
            die('new desktop Name is not Z-ZIP: %r' % entries.get('Name'))
        if not entries.get('Exec', '').startswith(new_name + ' '):
            die('new desktop Exec does not launch %s: %r' % (new_name, entries.get('Exec')))
        binary = root / ('usr/bin/' + new_name)
        if not binary.is_file() or not os.access(str(binary), os.X_OK):
            die('new binary missing or not executable: %s' % binary)
        worker = root / 'usr/libexec/z-zip/bin/worker'
        if not worker.is_file():
            die('bundled worker missing: %s' % worker)
        if old_desktops[0] == new_desktops[0]:
            die('old and new desktop entries use the same path')
        print('STAGE verify-new: %d files present, desktop=%s Name=%s Exec=%s' %
              (len(new_files), new_desktops[0], entries.get('Name'), entries.get('Exec')))
        print('RPM UPGRADE OK: %s-%s -> %s-%s, old files/desktop removed, Z-ZIP exposed'
              % (old_name, old_evr, new_name, new_evr))
        return 0
    finally:
        if args.keep:
            print('kept isolated root: %s' % root)
        else:
            run(prefix + ['rm', '-rf', str(root)], check=False)


if __name__ == '__main__':
    sys.exit(main())
