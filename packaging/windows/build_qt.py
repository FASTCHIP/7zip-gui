"""Build a private Qt 5.15.18 SDK for Windows x64 from pinned project inputs.

Uses only qtbase and qtsvg archives already kept in the Linux source bundle.
Never changes system Qt, the registry or the global PATH. Every output stays in
an explicit private prefix. Re-running requires fresh working and target paths.
"""
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import re
import shutil
import subprocess as sp
import sys
import tarfile
import time

ROOT = Path(__file__).resolve().parents[2]
HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from build_engine import msvc  # noqa: E402


def require(ok, message):
    if not ok:
        raise SystemExit(message)


def expected_inputs():
    path = ROOT / 'packaging' / 'qt.py'
    spec = importlib.util.spec_from_file_location('sez7_qt_inputs', path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module.VERSION, module.MODULES


def digest(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def extract_source(archive, target, name):
    with tarfile.open(archive, 'r:gz') as tar:
        names = tar.getnames()
        members = tar.getmembers()
        for member in members:
            require(member.isfile() or member.isdir(),
                    f'Unexpected archive member: {member.name}')
        tar.extractall(target, filter='data')
    found = [p for p in target.iterdir() if p.is_dir() and p.name.startswith(name + '-')]
    require(len(found) == 1, f'Expected one source tree for {name}, got {len(found)}')
    return found[0]


def run_logged(args, cwd, env, log, step, timeout=None, shell_cmd=None):
    started = time.monotonic()
    print(f'[{step}] start', flush=True)
    with log.open('xb') as stream:
        if shell_cmd is not None:
            proc = sp.run(shell_cmd, shell=True, executable=os.environ['ComSpec'],
                          cwd=cwd, env=env, stdout=stream, stderr=sp.STDOUT,
                          timeout=timeout)
        else:
            proc = sp.run([str(a) for a in args], cwd=cwd, env=env,
                          stdout=stream, stderr=sp.STDOUT, timeout=timeout)
    elapsed = round(time.monotonic() - started, 1)
    print(f'[{step}] rc={proc.returncode} elapsed={elapsed}s log={log.name}', flush=True)
    if proc.returncode:
        raise SystemExit(f'Step {step} failed with rc={proc.returncode}: {log}')
    return elapsed


def batch(path, *args):
    def quote(value):
        text = str(value)
        require('"' not in text, 'Unexpected quote in configure argument')
        return f'"{text}"' if ' ' in text or '\t' in text else text
    return f'call "{path}" ' + ' '.join(quote(a) for a in args)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--inputs', type=Path, required=True,
                        help='Directory holding qtbase.tar.gz and qtsvg.tar.gz')
    parser.add_argument('--work', type=Path, required=True,
                        help='New private build directory (sources, build trees, logs)')
    parser.add_argument('--prefix', type=Path, required=True,
                        help='New installation prefix for the private Qt SDK')
    args = parser.parse_args()
    inputs, work, prefix = args.inputs.resolve(), args.work.resolve(), args.prefix.resolve()
    require(os.name == 'nt' and struct_is_64bit(), 'Windows x64 Python required')
    require(not work.exists(), f'Build directory already exists: {work}')
    require(not prefix.exists(), f'Prefix already exists: {prefix}')
    version, modules = expected_inputs()
    require(version == '5.15.18', f'Unexpected Qt version: {version}')

    # Verify all inputs before creating a single output file.
    archives = {}
    for module in ('qtbase', 'qtsvg'):
        name = module + '.tar.gz'
        archive = inputs / name
        require(archive.is_file(), f'Missing source archive: {archive}')
        expected = modules[module][1]
        actual = digest(archive)
        require(actual == expected, f'Digest mismatch: {name}')
        print(f'Verified {name} {actual}', flush=True)
        archives[module] = archive

    work.mkdir(parents=True)
    prefix.mkdir(parents=True)
    srcroot = work / 'src'
    srcroot.mkdir()
    sources = {}
    for module in ('qtbase', 'qtsvg'):
        print(f'Extracting {module}...', flush=True)
        sources[module] = extract_source(archives[module], srcroot, module)

    env, tools = msvc()
    perl = shutil.which('perl')
    require(perl is not None, 'Perl is required for Qt syncqt')
    print('Perl:', perl, 'MSVC tools:', tools, flush=True)

    syncqt = sources['qtbase'] / 'bin' / 'syncqt.pl'
    require(syncqt.is_file(), f'Missing syncqt.pl: {syncqt}')
    for module in ('qtbase', 'qtsvg'):
        source = sources[module]
        run_logged([perl, '-w', syncqt, '-version', version, '-quiet', '.'],
                   source, env, work / f'sync-{module}.log',
                   f'sync-{module}', timeout=300)

    build_core = work / 'build-qtbase'
    build_core.mkdir()
    core_args = [
        '-opensource', '-confirm-license', '-release', '-shared',
        '-platform', 'win32-msvc', '-prefix', str(prefix),
        '-nomake', 'examples', '-nomake', 'tests',
        '-no-opengl', '-no-feature-vulkan', '-no-icu', '-no-pch',
        '-no-openssl', '-qt-pcre', '-qt-harfbuzz',
        '-qt-libjpeg', '-qt-libpng', '-qt-zlib', '-no-syncqt',
    ]
    configure = sources['qtbase'] / 'configure.bat'
    run_logged([], build_core, env, work / 'configure-qtbase.log', 'configure-qtbase',
               timeout=1200, shell_cmd=batch(configure, *core_args))
    nmake = tools / 'nmake.exe'
    run_logged([nmake, '/NOLOGO'], build_core, env, work / 'build-qtbase.log',
               'build-qtbase', timeout=7200)
    run_logged([nmake, '/NOLOGO', 'install'], build_core, env,
               work / 'install-qtbase.log', 'install-qtbase', timeout=1800)

    qmake = prefix / 'bin' / 'qmake.exe'
    require(qmake.is_file(), f'qmake was not installed: {qmake}')
    build_svg = work / 'build-qtsvg'
    build_svg.mkdir()
    svg_pro = sources['qtsvg'] / 'qtsvg.pro'
    require(svg_pro.is_file(), f'Missing qtsvg project: {svg_pro}')
    run_logged([qmake, str(svg_pro)], build_svg, env, work / 'configure-qtsvg.log',
               'configure-qtsvg', timeout=600)
    run_logged([nmake, '/NOLOGO'], build_svg, env, work / 'build-qtsvg.log',
               'build-qtsvg', timeout=1800)
    run_logged([nmake, '/NOLOGO', 'install'], build_svg, env,
               work / 'install-qtsvg.log', 'install-qtsvg', timeout=600)

    report = sp.run([sys.executable, ROOT / 'tests' / 'windows_qt.py', str(prefix)],
                    capture_output=True, text=True)
    print(report.stdout, end='')
    if report.stderr:
        print(report.stderr, file=sys.stderr, end='')
    require(report.returncode == 0, 'Qt SDK verification failed')
    manifest = {
        'version': version, 'toolchain': str(tools), 'perl': perl,
        'prefix': str(prefix),
        'inputs': {m: digest(archives[m]) for m in archives},
        'files': {str(p.relative_to(prefix)): p.stat().st_size
                  for p in sorted(prefix.rglob('*')) if p.is_file()
                  and p.name in ('qmake.exe', 'moc.exe', 'Qt5Widgets.dll', 'Qt5Core.dll',
                                 'qwindows.dll', 'Qt5Config.cmake')},
    }
    (work / 'qt-sdk.json').write_text(json.dumps(manifest, indent=2) + '\n', encoding='utf-8')
    print('Private Qt SDK ready:', prefix, flush=True)


def struct_is_64bit():
    import struct
    return struct.calcsize('P') == 8


if __name__ == '__main__':
    main()
