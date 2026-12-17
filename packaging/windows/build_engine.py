"""Offline Windows x64 engine bootstrap. Requires Python 3.12+ and VS 2022 C++ tools."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess as sp
import sys
import tarfile

ROOT = Path(__file__).resolve().parents[2]


def msvc():
    locator = Path(os.environ['ProgramFiles(x86)']) / 'Microsoft Visual Studio/Installer/vswhere.exe'
    path = sp.check_output([locator, '-latest', '-products', '*', '-version', '[17.0,18.0)',
                            '-requires', 'Microsoft.VisualStudio.Component.VC.Tools.x86.x64',
                            '-property', 'installationPath', '-utf8']).decode('utf-8-sig').strip()
    dev = Path(path) / 'Common7/Tools/VsDevCmd.bat'
    if not path or not dev.is_file():
        raise SystemExit('MSVC 2022 x64 build tools not found')
    # Capture the tool environment for child processes only, never modify the profile.
    raw = sp.check_output([os.environ['ComSpec'], '/d', '/u', '/c',
                           'call .\\VsDevCmd.bat -no_logo -arch=x64 -host_arch=x64 >nul && set'],
                          cwd=dev.parent,
                          env=dict(os.environ, PATH=str(locator.parent) + os.pathsep + os.environ['PATH']))
    env = {k.upper():v for line in raw.decode('utf-16le').splitlines()
           for k, _, v in [line.partition('=')] if k}
    tools = Path(env['VCTOOLSINSTALLDIR']) / 'bin/Hostx64/x64'
    if env.get('VSCMD_ARG_TGT_ARCH') != 'x64' or not (tools/'nmake.exe').is_file():
        raise SystemExit('VS environment did not select the x64 toolchain')
    env['PATH'] = str(tools) + os.pathsep + env['PATH']
    return env, tools


def build(dest):
    if os.name != 'nt' or sys.version_info < (3, 12):
        raise SystemExit('Use Windows with Python 3.12 or newer')
    if dest.exists():
        raise SystemExit(f'Use a new build folder; not overwriting {dest}')
    recipe = (ROOT/'packaging/engine.cmake').read_text(encoding='utf-8')
    source = re.search(r'^unpack\((7z[0-9]+-src\.tar\.xz) ([a-f0-9]{64}) engine\)$', recipe, re.M)
    if not source:
        raise SystemExit('Missing pinned 7-Zip source in engine.cmake')
    name, expected = source.groups()
    env, tools = msvc()
    src = dest/'source'
    with (ROOT/'third_party'/name).open('rb') as stream:
        if hashlib.file_digest(stream, 'sha256').hexdigest() != expected:
            raise SystemExit('Unexpected engine SHA-256')
        stream.seek(0)
        dest.mkdir(parents=True, exist_ok=False)
        src.mkdir()
        with tarfile.open(fileobj=stream, mode='r:xz') as archive:
            if any(not (m.isfile() or m.isdir()) for m in archive):
                raise SystemExit('Unsupported source member')
            archive.extractall(src, filter='data')
    print('Verified', name, expected, 'toolchain', tools, flush=True)
    temp = dest/'temp'
    temp.mkdir()
    env.update(TEMP=str(temp), TMP=str(temp))
    outputs = []
    for bundle, product in [('Alone2', '7zz.exe'), ('Format7zF', '7z.dll')]:
        folder = src/'CPP/7zip/Bundles'/bundle
        log = dest/(bundle+'.log')
        with log.open('xb') as f:
            proc = sp.run([tools/'nmake.exe', '/NOLOGO', 'PLATFORM=x64', 'O=x64', 'MP_NPROC=8'],
                          cwd=folder, env=env, stdout=f, stderr=sp.STDOUT)
        output = folder/'x64'/product
        if proc.returncode or not output.is_file():
            raise SystemExit(f'{bundle} failed: exit {proc.returncode}, see {log}')
        outputs.append(output)
        print('Built', product, output.stat().st_size, 'bytes', flush=True)
    # The generated 7z.lib from the bundle has PRIVATE exports stripped; build
    # an import library from the DLL's public export list for the worker.
    import_lib = temp/'7z.lib'
    lib_log = dest/'importlib.log'
    with lib_log.open('xb') as f:
        proc = sp.run([tools/'lib.exe', '/NOLOGO', '/def:' + str(ROOT/'packaging/windows/7z.def'),
                       '/out:' + str(import_lib), '/machine:x64'],
                      env=env, stdout=f, stderr=sp.STDOUT)
    if proc.returncode or not import_lib.is_file():
        raise SystemExit(f'import library failed: see {lib_log}')
    outputs.append(import_lib)
    stage = dest/'testing'
    stage.mkdir()
    for output in outputs:
        shutil.copyfile(output, stage/output.name)
    report = sp.run([sys.executable, ROOT/'tests/windows_engine.py', stage], stdout=sp.PIPE, stderr=sp.STDOUT)
    (dest/'smoke.log').write_bytes(report.stdout)
    sys.stdout.buffer.write(report.stdout)
    if report.returncode:
        raise SystemExit(report.returncode)
    stage.rename(dest/'bin')
    print('Verified private engine:', dest/'bin')


if __name__ == '__main__':
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('destination', type=Path, help='New, separate build directory')
    build(ap.parse_args().destination.resolve())
