"""Verify the installed Windows x64 private Qt prefix before using it."""
from pathlib import Path
import os
import subprocess as sp
import sys


def require(ok, message):
    if not ok:
        raise SystemExit(message)


def pe_machine(path):
    with path.open('rb') as stream:
        require(stream.read(2) == b'MZ', f'Not an executable: {path}')
        stream.seek(60)
        offset = int.from_bytes(stream.read(4), 'little')
        stream.seek(offset)
        require(stream.read(4) == b'PE\x00\x00', f'Not a PE image: {path}')
        machine = stream.read(2)
    return int.from_bytes(machine, 'little')


def main(prefix):
    prefix = Path(prefix).resolve()
    required = [
        'bin/qmake.exe', 'bin/moc.exe', 'bin/Qt5Widgets.dll',
        'bin/Qt5Core.dll', 'bin/Qt5Gui.dll', 'plugins/platforms/qwindows.dll',
        'lib/cmake/Qt5/Qt5Config.cmake', 'include/QtWidgets/QApplication',
    ]
    for rel in required:
        require((prefix / rel).is_file(), f'Missing Qt component: {rel}')
    for rel in required:
        if rel.endswith('.exe') or rel.endswith('.dll'):
            machine = pe_machine(prefix / rel)
            require(machine == 0x8664, f'Not an x64 image: {rel} (machine=0x{machine:x})')

    env = {k: v for k, v in os.environ.items()
           if k.upper() not in ('QT_PLUGIN_PATH', 'QMAKESPEC', 'QMAKEPATH', 'QTDIR')}
    qmake = prefix / 'bin' / 'qmake.exe'

    def query(*args):
        proc = sp.run([str(qmake), *args], env=env, capture_output=True,
                      text=True, timeout=30)
        require(proc.returncode == 0, f'qmake failed: {args} rc={proc.returncode}')
        return proc.stdout.strip()

    require(query('-query', 'QT_VERSION') == '5.15.18', 'Qt version is not 5.15.18')
    for key, expected in [('QT_INSTALL_PREFIX', prefix),
                          ('QT_INSTALL_BINS', prefix / 'bin'),
                          ('QT_INSTALL_LIBS', prefix / 'lib'),
                          ('QT_INSTALL_PLUGINS', prefix / 'plugins')]:
        actual = Path(query('-query', key).replace('/', os.sep)).resolve()
        require(actual == expected.resolve(), f'{key} points outside prefix: {actual}')
    moc = prefix / 'bin' / 'moc.exe'
    proc = sp.run([str(moc), '-v'], env=env, capture_output=True, text=True, timeout=30)
    require(proc.returncode == 0, 'moc did not run')
    require('5.15.18' in (proc.stdout + proc.stderr), 'moc version is not 5.15.18')
    print('QT PRIVATE OK 5.15.18 x64', prefix)


if __name__ == '__main__':
    main(sys.argv[1])
