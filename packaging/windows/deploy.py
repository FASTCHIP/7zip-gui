"""Stage a self-contained Windows x64 directory: GUI, worker, engine, codecs, Qt.

Inputs are read-only: the Release build tree (``--release``), the private Qt
SDK (``--qt``). Nothing is installed into the system, the registry or the Qt
SDK; every file is copied into ``--out`` and the dependency closure of every
staged PE image is resolved from ``--out`` itself.

The layout is flat, because the GUI resolves both helpers next to its own
executable (src/backend.cpp, src/jobs.cpp: applicationDirPath()+"/7zz.exe",
applicationDirPath()+"/worker.exe"):

    <out>/7zip-gui.exe  worker.exe  7zz.exe  7z.dll
         lz4.exe  brotli.exe  lzip.exe
         Qt5Core.dll Qt5Gui.dll Qt5Widgets.dll [Qt5Svg.dll]
         plugins/platforms/qwindows.dll qoffscreen.dll
         plugins/imageformats/*.dll plugins/iconengines/*.dll plugins/styles/*.dll
         qt.conf  standalone-manifest.txt

Qt loads plugins from ``<exe dir>/plugins`` on its own; ``qt.conf`` pins that
path so a stray QT_PLUGIN_PATH in the parent environment cannot redirect it.

Usage:
    python packaging/windows/deploy.py --release <build>/Release \
        --qt <private-qt> --out <staging dir> [--force]
"""
import argparse
import hashlib
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys

# Programs and DLLs produced by the CMake build (Release).
BINARIES = ('7zip-gui.exe', 'worker.exe', '7zz.exe', '7z.dll',
            'lz4.exe', 'brotli.exe', 'lzip.exe')

# Qt runtime DLLs the application links against directly. Qt5Svg is required by
# the icon engine and by the SVG image format plugin.
QT_DLLS = ('Qt5Core.dll', 'Qt5Gui.dll', 'Qt5Widgets.dll', 'Qt5Svg.dll')

# Plugins, relative to <qt>/plugins. The PNG handler is compiled into Qt5Gui,
# so imageformats carries gif/ico/jpeg/svg only.
PLUGINS = (
    'platforms/qwindows.dll',
    'platforms/qoffscreen.dll',      # offscreen test runs
    'imageformats/qgif.dll',
    'imageformats/qico.dll',
    'imageformats/qjpeg.dll',
    'imageformats/qsvg.dll',
    'iconengines/qsvgicon.dll',
    'styles/qwindowsvistastyle.dll',
)

# DLLs that ship with Windows and must never be copied.
SYSTEM_DLLS = {
    'kernel32.dll', 'user32.dll', 'advapi32.dll', 'ole32.dll', 'oleaut32.dll',
    'shell32.dll', 'msvcrt.dll', 'ws2_32.dll', 'rpcrt4.dll', 'gdi32.dll',
    'version.dll', 'shlwapi.dll', 'comdlg32.dll', 'comctl32.dll', 'imm32.dll',
    'winmm.dll', 'uxtheme.dll', 'dwmapi.dll', 'dnsapi.dll', 'iphlpapi.dll',
    'netapi32.dll', 'secur32.dll', 'crypt32.dll', 'bcrypt.dll', 'ntdll.dll',
    'userenv.dll', 'psapi.dll', 'dbghelp.dll', 'setupapi.dll', 'mpr.dll',
    'wtsapi32.dll', 'powrprof.dll', 'winspool.drv', 'mswsock.dll',
    # Graphics/DirectX modules Qt5Gui links against on Windows 10/11.
    'd3d11.dll', 'd3d12.dll', 'dxgi.dll', 'd2d1.dll', 'd3d9.dll',
    'd3dcompiler_47.dll', 'opengl32.dll', 'dwrite.dll', 'dcomp.dll',
    'wininet.dll', 'urlmon.dll', 'winhttp.dll', 'usp10.dll', 'msimg32.dll',
}
SYSTEM_PREFIXES = ('api-ms-win-', 'ext-ms-', 'vcruntime', 'msvcp', 'ucrtbase',
                   'concrt', 'msvcr')


def sha256(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def pe_imports(path):
    """Imported DLL names of a PE image, read with the standard library only."""
    data = path.read_bytes()
    if data[:2] != b'MZ':
        raise SystemExit('%s is not a PE image' % path)
    pe = struct.unpack_from('<I', data, 0x3C)[0]
    if data[pe:pe + 4] != b'PE\0\0':
        raise SystemExit('%s has no PE signature' % path)
    sections = struct.unpack_from('<H', data, pe + 6)[0]
    opt_size = struct.unpack_from('<H', data, pe + 20)[0]
    opt = pe + 24
    magic = struct.unpack_from('<H', data, opt)[0]
    if magic not in (0x10b, 0x20b):
        raise SystemExit('%s: unknown optional header %#x' % (path, magic))
    directories = opt + (96 if magic == 0x10b else 112)
    import_rva = struct.unpack_from('<I', data, directories + 8)[0]
    section_table = opt + opt_size
    sections_map = []
    for index in range(sections):
        base = section_table + index * 40
        vsize, vaddr, rawsize, rawptr = struct.unpack_from('<IIII', data, base + 8)
        sections_map.append((vaddr, max(vsize, rawsize), rawptr, rawsize))

    def offset(rva):
        for vaddr, size, rawptr, rawsize in sections_map:
            if vaddr <= rva < vaddr + size:
                return rawptr + (rva - vaddr)
        raise SystemExit('%s: RVA %#x outside every section' % (path, rva))

    names = []
    if import_rva:
        entry = offset(import_rva)
        while True:
            descriptor = data[entry:entry + 20]
            if len(descriptor) < 20 or descriptor == b'\0' * 20:
                break
            name_rva = struct.unpack_from('<I', descriptor, 12)[0]
            if not name_rva:
                break
            at = offset(name_rva)
            name = data[at:data.index(b'\0', at)].decode('ascii', 'replace')
            if name.lower() not in {n.lower() for n in names}:
                names.append(name)
            entry += 20
    return names


def external(dlls):
    """Imports that are neither Windows system DLLs nor covered by a prefix."""
    out = []
    for name in dlls:
        low = name.lower()
        if low in SYSTEM_DLLS or low.startswith(SYSTEM_PREFIXES):
            continue
        out.append(name)
    return out


def find_dumpbin():
    """dumpbin from PATH or from the Visual Studio Build Tools install."""
    tool = shutil.which('dumpbin') or shutil.which('dumpbin.exe')
    if tool:
        return tool
    for base in (r'C:\Program Files\Microsoft Visual Studio',
                 r'C:\Program Files (x86)\Microsoft Visual Studio'):
        root = Path(base)
        if not root.is_dir():
            continue
        for candidate in sorted(root.glob('*/*/VC/Tools/MSVC/*/bin/Hostx64/x64/dumpbin.exe'),
                               reverse=True):
            if candidate.is_file():
                return str(candidate)
    return None


def dumpbin_imports(path):
    """Optional cross-check through dumpbin when the toolchain is reachable."""
    tool = find_dumpbin()
    if not tool:
        return None
    try:
        text = subprocess.run([tool, '/nologo', '/dependents', str(path)],
                              capture_output=True, text=True, timeout=180).stdout
    except (OSError, subprocess.SubprocessError):
        return None
    found = []
    inside = False
    for line in text.splitlines():
        stripped = line.strip()
        if stripped.lower().startswith('image has the following dependencies'):
            inside = True
            continue
        if not inside:
            continue
        if not stripped:
            if found:
                break
            continue
        if re.fullmatch(r'[\w.+-]+\.dll', stripped, re.IGNORECASE):
            found.append(stripped)
    return found or None


def stage_qt(plan, release, qt, out):
    for name in BINARIES:
        source = release / name
        if not source.is_file():
            raise SystemExit('Missing build output: %s' % source)
        plan.append((source, out / name))

    for name in QT_DLLS:
        source = qt / 'bin' / name
        if not source.is_file():
            raise SystemExit('Missing Qt runtime: %s' % source)
        plan.append((source, out / name))

    for rel in PLUGINS:
        source = qt / 'plugins' / rel
        if not source.is_file():
            raise SystemExit('Missing Qt plugin: %s' % source)
        if not source.resolve().is_relative_to(qt.resolve()):
            raise SystemExit('Plugin escapes the Qt SDK: %s' % source)
        plan.append((source, out / 'plugins' / rel))


def copy_plan(plan):
    seen = set()
    for source, target in plan:
        key = str(target).lower()
        if key in seen:
            continue
        seen.add(key)
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, target)
        yield target


def resolve_closure(out, qt):
    """Copy every non-system dependency that is still missing from ``out``.

    The copy is iterative: a Qt DLL pulled in this way may itself need another
    one (Qt5Svg -> Qt5Widgets -> Qt5Gui -> Qt5Core, plugin -> Qt5Gui, ...).
    """
    qt_bin = qt / 'bin'
    index = {}
    for path in out.rglob('*'):
        if path.is_file():
            index.setdefault(path.name.lower(), path)
    pulled = []
    queue = [p for p in out.rglob('*.dll')] + \
            [p for p in out.glob('*.exe')]
    checked = set()
    while queue:
        path = queue.pop()
        if str(path).lower() in checked:
            continue
        checked.add(str(path).lower())
        for name in external(pe_imports(path)):
            key = name.lower()
            if key in index:
                continue
            source = qt_bin / name
            if not source.is_file():
                raise SystemExit('%s imports %s, which is neither in %s nor in %s'
                                 % (path.name, name, out, qt_bin))
            target = out / name
            shutil.copy2(source, target)
            index[key] = target
            pulled.append(target)
            queue.append(target)
    return pulled, index


def embedded(data, needle):
    """Offsets where ``needle`` appears as UTF-8/latin-1 or UTF-16-LE text."""
    hits = []
    for encoded in (needle.encode('utf-8'), needle.encode('utf-16-le')):
        start = data.find(encoded)
        while start >= 0:
            hits.append(start)
            start = data.find(encoded, start + 1)
    return hits


def verify(out, qt):
    """No staged image may depend on anything outside ``out`` or Windows.

    Two separate rules, because the Qt runtime and our own programs differ:

    * every import of every staged image must resolve inside ``out``;
    * our own programs must not carry a single reference to the Qt SDK path --
      they are built from the SDK but must never point back into it;
    * the Qt DLLs themselves embed source-file strings from Q_ASSERT (qtbase
      header paths) and keep no loader prefix, because the release Qt is built
      without one and ``qt.conf`` pins ``Prefix=.``. Those hits are reported as
      notes instead of failures, but a ``qt_prfxpath``/``qt_plugpath`` record --
      which would redirect plugin and library lookup into the SDK -- is an error.
    """
    problems, notes = [], []
    qt_low = str(qt.resolve()).lower()
    needles = [qt_low, qt_low.replace('\\', '/')]
    own = {name.lower() for name in BINARIES}
    for path in list(out.glob('*.exe')) + list(out.glob('*.dll')) + \
            list((out / 'plugins').rglob('*.dll')):
        for name in external(pe_imports(path)):
            if not (out / name).is_file():
                problems.append('%s -> %s (missing)' % (path.relative_to(out), name))
        from_dumpbin = dumpbin_imports(path)
        if from_dumpbin:
            for name in external(from_dumpbin):
                if not (out / name).is_file():
                    problems.append('%s -> %s (dumpbin, missing)'
                                    % (path.relative_to(out), name))
        data = path.read_bytes().lower()
        hits = sum(len(embedded(data, needle)) for needle in needles)
        if hits:
            if path.name.lower() in own:
                problems.append('%s embeds the Qt SDK path %r'
                                % (path.relative_to(out), qt_low))
            else:
                notes.append('%s carries %d assert source-path reference(s) to the SDK'
                             % (path.relative_to(out), hits))
        for record in ('qt_prfxpath', 'qt_plugpath', 'qt_bins'):
            if embedded(data, record):
                problems.append('%s embeds a %s record (loader prefix)'
                                % (path.relative_to(out), record))
    return problems, notes


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--release', type=Path, required=True,
                    help='CMake Release output directory with the built binaries')
    ap.add_argument('--qt', type=Path, required=True,
                    help='private Qt 5.15 SDK root (bin/ and plugins/)')
    ap.add_argument('--out', type=Path, required=True,
                    help='staging directory for the self-contained tree')
    ap.add_argument('--force', action='store_true',
                    help='replace an existing non-empty output directory')
    args = ap.parse_args()

    release = args.release.resolve()
    qt = args.qt.resolve()
    out = args.out.resolve()
    if not release.is_dir():
        raise SystemExit('Missing Release directory: %s' % release)
    if not (qt / 'bin').is_dir() or not (qt / 'plugins').is_dir():
        raise SystemExit('Not a Qt SDK root: %s' % qt)
    for module in ('Qt5', 'Qt5Widgets'):
        if not (qt / 'lib' / 'cmake' / module).is_dir():
            raise SystemExit('Missing %s CMake package under %s' % (module, qt))
    if out == release or out == qt or out.is_relative_to(release) or out.is_relative_to(qt):
        raise SystemExit('Output directory must be outside the build tree and the SDK')

    if out.exists():
        if any(out.iterdir()):
            if not args.force:
                raise SystemExit('Output directory is not empty: %s (use --force)' % out)
            shutil.rmtree(out)
    out.mkdir(parents=True, exist_ok=True)

    plan = []
    stage_qt(plan, release, qt, out)
    copied = list(copy_plan(plan))
    pulled, _index = resolve_closure(out, qt)
    copied.extend(pulled)

    version = 'unknown'
    qmake = qt / 'bin' / 'qmake.exe'
    if qmake.is_file():
        try:
            version = subprocess.run([str(qmake), '-query', 'QT_VERSION'],
                                     capture_output=True, text=True,
                                     timeout=60).stdout.strip() or 'unknown'
        except (OSError, subprocess.SubprocessError):
            version = 'unknown'

    (out / 'qt.conf').write_text('[Paths]\nPrefix=.\nPlugins=plugins\n',
                                 encoding='utf-8', newline='\n')

    problems, notes = verify(out, qt)
    if problems:
        raise SystemExit('Staged tree is not self-contained:\n  ' + '\n  '.join(problems))

    lines = ['7zip-gui Windows x64 standalone tree',
             'Qt version: %s' % version,
             'source Release: %s' % release,
             'source Qt: %s' % qt,
             '']
    if notes:
        lines.append('notes:')
        lines.extend('  ' + note for note in notes)
        lines.append('')
    lines.extend(['size | sha256 | relative path'])
    total = 0
    for path in sorted(p for p in out.rglob('*') if p.is_file()):
        size = path.stat().st_size
        total += size
        lines.append('%10d %s %s' % (size, sha256(path),
                                     path.relative_to(out).as_posix()))
    lines.append('')
    lines.append('total %d bytes in %d files'
                 % (total, sum(1 for p in out.rglob('*') if p.is_file())))
    (out / 'standalone-manifest.txt').write_text('\n'.join(lines) + '\n',
                                                 encoding='utf-8', newline='\n')

    print('STAGED', out)
    for target in copied:
        print('  %10d %s' % (target.stat().st_size, target.relative_to(out).as_posix()))
    if pulled:
        print('DEPENDENCY CLOSURE', ', '.join(p.name for p in pulled))
    print('STANDALONE DEPLOY OK: %d files, %d bytes'
          % (sum(1 for p in out.rglob('*') if p.is_file()), total))


if __name__ == '__main__':
    sys.exit(main())