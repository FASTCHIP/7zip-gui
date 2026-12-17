"""Stage a self-contained Windows x64 directory: GUI, worker, engine, codecs, Qt and VC runtime.

Inputs are read-only: the CMake build tree (``--build``, default the parent of
``--release``), the private Qt 5.15 SDK (``--qt``), the pinned Qt source archives
for license texts (``--qt-sources``, default ``<build>/../qt-inputs`` or
``third_party/qt``) and the Visual C++ redistributable folders (``--vc-runtime``
and ``--ucrt``, auto-detected in the Build Tools / Windows Kits). Nothing is
installed into the system, the registry or the SDK.

The layout follows the Linux install prefix so the application's existing
``applicationDirPath() + "/../share/7zip-gui"`` lookup works unchanged:

    <out>/bin/7zip-gui.exe  worker.exe  7zz.exe  7z.dll
         lz4.exe  brotli.exe  lzip.exe
         Qt5Core.dll Qt5Gui.dll Qt5Widgets.dll Qt5Svg.dll
         vcruntime140.dll msvcp140.dll ...  ucrtbase.dll api-ms-win-crt-*.dll ...
         plugins/platforms/qwindows.dll qoffscreen.dll
         plugins/imageformats/*.dll plugins/iconengines/*.dll plugins/styles/*.dll
         qt.conf
    <out>/share/7zip-gui/fonts/*.ttf *.ttc
         help-ru.txt help-en.txt README.md THIRD_PARTY_NOTICES.md
         licenses/7zip/... licenses/zstd/... licenses/lz4/... licenses/brotli/...
         licenses/lzip/... licenses/qtbase/... licenses/qtsvg/...
         licenses/fonts/... licenses/credits.txt licenses/sources.txt
    <out>/standalone-manifest.txt

``cmake --install`` populates the programs, fonts, help and component licenses
from the build; this script adds Qt runtime/plugins, app-local VC++/UCRT
runtime and the Qt/font license texts, then verifies that every PE import is
resolved inside ``bin``.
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
import tarfile

# Programs and DLLs produced by the CMake build (Release).
BINARIES = ('7zip-gui.exe', 'worker.exe', '7zz.exe', '7z.dll',
            'lz4.exe', 'brotli.exe', 'lzip.exe')

# Qt runtime DLLs the application links against directly.
QT_DLLS = ('Qt5Core.dll', 'Qt5Gui.dll', 'Qt5Widgets.dll', 'Qt5Svg.dll')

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
    'd3d11.dll', 'd3d12.dll', 'dxgi.dll', 'd2d1.dll', 'd3d9.dll',
    'd3dcompiler_47.dll', 'opengl32.dll', 'dwrite.dll', 'dcomp.dll',
    'wininet.dll', 'urlmon.dll', 'winhttp.dll', 'usp10.dll', 'msimg32.dll',
}
# OS API-set contracts are resolved by the loader, not files we copy.
API_SET_PREFIXES = ('api-ms-win-core-', 'api-ms-win-service-', 'ext-ms-')
SYSTEM_PREFIXES = ('msvcr',)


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


def is_os_import(name):
    low = name.lower()
    return low in SYSTEM_DLLS or low.startswith(SYSTEM_PREFIXES) or low.startswith(API_SET_PREFIXES)


def external(dlls):
    """Imports that must be resolved inside the staged tree."""
    return [name for name in dlls if not is_os_import(name)]


def find_dumpbin():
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


def find_vc_runtime(hint):
    if hint:
        path = Path(hint).resolve()
        if not (path / 'vcruntime140.dll').is_file():
            raise SystemExit('Missing vcruntime140.dll in %s' % path)
        return path
    roots = [Path(r'C:\Program Files (x86)\Microsoft Visual Studio'),
             Path(r'C:\Program Files\Microsoft Visual Studio')]
    candidates = []
    for root in roots:
        if root.is_dir():
            candidates.extend(root.glob('*/*/VC/Redist/MSVC/*/x64/Microsoft.VC14*.CRT'))
    candidates = sorted([p for p in candidates if (p / 'vcruntime140.dll').is_file()],
                        key=lambda p: p.as_posix().lower(), reverse=True)
    if not candidates:
        raise SystemExit('VC++ x64 CRT redist folder not found; pass --vc-runtime')
    return candidates[0]


def find_ucrt(hint):
    if hint:
        path = Path(hint).resolve()
        if not (path / 'ucrtbase.dll').is_file():
            raise SystemExit('Missing ucrtbase.dll in %s' % path)
        return path
    candidates = []
    kits = Path(r'C:\Program Files (x86)\Windows Kits\10\Redist')
    if kits.is_dir():
        for p in kits.glob('*/ucrt/DLLs/x64'):
            if (p / 'ucrtbase.dll').is_file():
                candidates.append(p)
        generic = kits / 'ucrt/DLLs/x64'
        if (generic / 'ucrtbase.dll').is_file():
            candidates.append(generic)
    if not candidates:
        raise SystemExit('UCRT x64 redist folder not found; pass --ucrt')
    return sorted(candidates, key=lambda p: p.as_posix().lower(), reverse=True)[0]


def find_qt_sources(hint, build, repo):
    if hint:
        candidates = [Path(hint).resolve()]
    else:
        candidates = [build.parent / 'qt-inputs', repo / 'third_party' / 'qt']
    for folder in candidates:
        if (folder / 'qtbase.tar.gz').is_file() and (folder / 'qtsvg.tar.gz').is_file():
            return folder
    raise SystemExit('Qt source archives not found (need qtbase.tar.gz and qtsvg.tar.gz); '
                     'pass --qt-sources')


def stage_runtime(bindir, vc_dir, ucrt_dir):
    staged = []
    for source in sorted(vc_dir.glob('*.dll')) + sorted(ucrt_dir.glob('*.dll')):
        target = bindir / source.name
        shutil.copy2(source, target)
        staged.append(target)
    return staged


def stage_qt_runtime(bindir, qt):
    for name in QT_DLLS:
        source = qt / 'bin' / name
        if not source.is_file():
            raise SystemExit('Missing Qt runtime: %s' % source)
        shutil.copy2(source, bindir / name)
    for rel in PLUGINS:
        source = qt / 'plugins' / rel
        if not source.is_file():
            raise SystemExit('Missing Qt plugin: %s' % source)
        if not source.resolve().is_relative_to(qt.resolve()):
            raise SystemExit('Plugin escapes the Qt SDK: %s' % source)
        target = bindir / 'plugins' / rel
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, target)


def extract_qt_licenses(licenses, qt_sources, repo):
    sys.path.insert(0, str(repo / 'packaging'))
    try:
        import qt as qtmeta
    finally:
        sys.path.pop(0)
    lines = ['Qt 5.15.18 private Windows x64 SDK', '']
    for module in ('qtbase', 'qtsvg'):
        archive = qt_sources / (module + '.tar.gz')
        if not archive.is_file():
            raise SystemExit('Missing Qt source archive for licenses: %s' % archive)
        rev, digest = qtmeta.MODULES[module]
        if sha256(archive) != digest:
            raise SystemExit('Qt source archive digest mismatch: %s' % archive)
        target_root = licenses / module
        target_root.mkdir(parents=True, exist_ok=True)
        with tarfile.open(archive, 'r:gz') as tar:
            for member in tar:
                parts = Path(member.name).parts[1:]
                if not member.isfile() or not parts or '..' in parts:
                    continue
                leaf = parts[-1].lower()
                if not (leaf.startswith(('license', 'copying', 'copyright', 'notice', 'licence'))
                        or leaf == 'qt_attribution.json'):
                    continue
                dest = target_root / Path(*parts)
                dest.parent.mkdir(parents=True, exist_ok=True)
                stream = tar.extractfile(member)
                if stream is None:
                    continue
                with stream:
                    dest.write_bytes(stream.read())
        if not (target_root / 'LICENSE.LGPL3').is_file():
            raise SystemExit('Missing Qt license in %s' % module)
        lines.append('https://codeload.github.com/qt/%s/tar.gz/%s sha256=%s' % (module, rev, digest))
    return lines


def stage_licenses(out, qt_sources, repo, qt, pulled, version):
    share = out / 'share' / '7zip-gui'
    licenses = share / 'licenses'
    if not (licenses / '7zip' / 'License.txt').is_file():
        raise SystemExit('cmake --install did not stage the 7zip license')
    lines = extract_qt_licenses(licenses, qt_sources, repo)
    font_target = licenses / 'fonts'
    font_target.mkdir(parents=True, exist_ok=True)
    font_source = repo / 'third_party' / 'font-licenses'
    if not font_source.is_dir():
        raise SystemExit('Missing font license directory: %s' % font_source)
    font_files = sorted(p for p in font_source.iterdir() if p.is_file())
    if not font_files:
        raise SystemExit('Missing font licenses in %s' % font_source)
    for path in font_files:
        shutil.copy2(path, font_target / path.name)
    lines.extend(['', 'Font license sources:', '  DejaVu Fonts: https://github.com/dejavu-fonts/dejavu-fonts',
                  '  Noto Sans CJK: https://github.com/notofonts/noto-cjk',
                  '  Noto Color Emoji: https://github.com/googlefonts/noto-emoji'])
    lines.extend(['', 'Staged Qt files (SDK SHA-256 | staged SHA-256 | relative path):'])
    qt_pairs = [(qt / 'bin' / name, out / 'bin' / name, name) for name in QT_DLLS]
    qt_pairs += [(qt / 'plugins' / rel, out / 'bin' / 'plugins' / rel, 'plugins/' + rel)
                 for rel in PLUGINS]
    qt_pairs += [(qt / 'bin' / p.name, p, p.name) for p in pulled]
    for original, staged, rel in qt_pairs:
        if original.is_file() and staged.is_file():
            lines.append('%s %s %s' % (sha256(original), sha256(staged), rel))
    (licenses / 'sources.txt').write_text('\n'.join(lines) + '\n', encoding='utf-8', newline='\n')
    shutil.copyfile(repo / 'THIRD_PARTY_NOTICES.md', licenses / 'credits.txt')


def resolve_closure(bindir, qt):
    """Copy every non-system dependency that is still missing from ``bindir``."""
    index = {}
    for path in bindir.rglob('*'):
        if path.is_file():
            index.setdefault(path.name.lower(), path)
    pulled = []
    queue = [p for p in bindir.rglob('*.dll')] + [p for p in bindir.glob('*.exe')]
    checked = set()
    while queue:
        path = queue.pop()
        key_path = str(path).lower()
        if key_path in checked:
            continue
        checked.add(key_path)
        for name in external(pe_imports(path)):
            key = name.lower()
            if key in index:
                continue
            source = qt / 'bin' / name
            if not source.is_file():
                raise SystemExit('%s imports %s, which is neither in bin/ nor in the Qt SDK'
                                 % (path.name, name))
            target = bindir / name
            shutil.copy2(source, target)
            index[key] = target
            pulled.append(target)
            queue.append(target)
    return pulled


def embedded(data, needle):
    hits = []
    for encoded in (needle.encode('utf-8'), needle.encode('utf-16-le')):
        start = data.find(encoded)
        while start >= 0:
            hits.append(start)
            start = data.find(encoded, start + 1)
    return hits


def verify(out, qt):
    bindir = out / 'bin'
    share = out / 'share' / '7zip-gui'
    licenses = share / 'licenses'
    problems, notes = [], []
    qt_low = str(qt.resolve()).lower()
    needles = [qt_low, qt_low.replace('\\', '/')]
    own = {name.lower() for name in BINARIES}
    images = list(bindir.glob('*.exe')) + list(bindir.glob('*.dll')) + \
        list((bindir / 'plugins').rglob('*.dll'))
    for path in images:
        imports = pe_imports(path)
        for name in external(imports):
            if not (bindir / name).is_file():
                problems.append('%s -> %s (missing)' % (path.relative_to(out), name))
        for name in imports:
            low = name.lower()
            if low.startswith('api-ms-win-crt-') and not (bindir / name).is_file():
                problems.append('%s -> %s (missing UCRT api-set)' % (path.relative_to(out), name))
        from_dumpbin = dumpbin_imports(path)
        if from_dumpbin:
            for name in external(from_dumpbin):
                if not (bindir / name).is_file():
                    problems.append('%s -> %s (dumpbin, missing)' % (path.relative_to(out), name))
        data = path.read_bytes().lower()
        hits = sum(len(embedded(data, needle)) for needle in needles)
        if hits:
            if path.name.lower() in own:
                problems.append('%s embeds the Qt SDK path %r' % (path.relative_to(out), qt_low))
            else:
                notes.append('%s carries %d assert source-path reference(s) to the SDK'
                             % (path.relative_to(out), hits))
        for record in ('qt_prfxpath', 'qt_plugpath', 'qt_bins'):
            if embedded(data, record):
                problems.append('%s embeds a %s record (loader prefix)'
                                % (path.relative_to(out), record))
    required = [
        share / 'help-ru.txt', share / 'help-en.txt', share / 'README.md',
        share / 'THIRD_PARTY_NOTICES.md',
        licenses / 'credits.txt', licenses / 'sources.txt',
        licenses / '7zip' / 'License.txt', licenses / '7zip' / 'unRarLicense.txt',
        licenses / 'zstd' / 'LICENSE', licenses / 'lz4' / 'COPYING',
        licenses / 'brotli' / 'LICENSE', licenses / 'lzip' / 'COPYING',
        licenses / 'qtbase' / 'LICENSE.LGPL3', licenses / 'qtsvg' / 'LICENSE.LGPL3',
        bindir / 'vcruntime140.dll', bindir / 'msvcp140.dll', bindir / 'ucrtbase.dll',
        bindir / 'qt.conf',
    ]
    for path in required:
        if not path.is_file():
            problems.append('missing staged file: %s' % path.relative_to(out))
    if not list((share / 'fonts').glob('*.tt*')):
        problems.append('missing staged fonts under share/7zip-gui/fonts')
    return problems, notes


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--release', type=Path, required=True,
                    help='CMake Release output directory with the built binaries')
    ap.add_argument('--build', type=Path,
                    help='CMake build tree (default: parent of --release)')
    ap.add_argument('--qt', type=Path, required=True,
                    help='private Qt 5.15 SDK root (bin/ and plugins/)')
    ap.add_argument('--qt-sources', type=Path,
                    help='folder with qtbase.tar.gz and qtsvg.tar.gz (license texts)')
    ap.add_argument('--vc-runtime', type=Path,
                    help='Microsoft.VC143.CRT x64 redist folder (auto-detected by default)')
    ap.add_argument('--ucrt', type=Path,
                    help='Windows Kits ucrt/DLLs/x64 folder (auto-detected by default)')
    ap.add_argument('--out', type=Path, required=True,
                    help='staging directory for the self-contained tree')
    ap.add_argument('--force', action='store_true',
                    help='replace an existing non-empty output directory')
    args = ap.parse_args()

    release = args.release.resolve()
    build = args.build.resolve() if args.build else release.parent
    qt = args.qt.resolve()
    out = args.out.resolve()
    repo = Path(__file__).resolve().parents[2]
    if not release.is_dir():
        raise SystemExit('Missing Release directory: %s' % release)
    if not (build / 'CMakeCache.txt').is_file():
        raise SystemExit('Not a configured CMake build tree: %s' % build)
    for name in BINARIES:
        if not (release / name).is_file():
            raise SystemExit('Missing build output: %s' % (release / name))
    if not (qt / 'bin').is_dir() or not (qt / 'plugins').is_dir():
        raise SystemExit('Not a Qt SDK root: %s' % qt)
    if out == release or out == qt or out.is_relative_to(release) or out.is_relative_to(qt):
        raise SystemExit('Output directory must be outside the build tree and the SDK')
    if out.exists():
        if any(out.iterdir()):
            if not args.force:
                raise SystemExit('Output directory is not empty: %s (use --force)' % out)
            shutil.rmtree(out)
    out.mkdir(parents=True, exist_ok=True)

    cmake = shutil.which('cmake')
    if not cmake:
        raise SystemExit('cmake is required on PATH for cmake --install')
    installed = subprocess.run([cmake, '--install', str(build), '--config', 'Release',
                                '--prefix', str(out)], capture_output=True, text=True, timeout=600)
    if installed.returncode:
        raise SystemExit('cmake --install failed:\n' + (installed.stdout + installed.stderr)[-2000:])
    bindir = out / 'bin'
    for name in BINARIES:
        if not (bindir / name).is_file():
            raise SystemExit('cmake --install did not install bin/%s' % name)

    qt_sources = find_qt_sources(args.qt_sources, build, repo)
    vc_dir = find_vc_runtime(args.vc_runtime)
    ucrt_dir = find_ucrt(args.ucrt)
    stage_qt_runtime(bindir, qt)
    runtime_files = stage_runtime(bindir, vc_dir, ucrt_dir)
    pulled = resolve_closure(bindir, qt)

    version = 'unknown'
    qmake = qt / 'bin' / 'qmake.exe'
    if qmake.is_file():
        try:
            version = subprocess.run([str(qmake), '-query', 'QT_VERSION'],
                                     capture_output=True, text=True,
                                     timeout=60).stdout.strip() or 'unknown'
        except (OSError, subprocess.SubprocessError):
            version = 'unknown'

    (bindir / 'qt.conf').write_text('[Paths]\nPrefix=.\nPlugins=plugins\n',
                                    encoding='utf-8', newline='\n')
    stage_licenses(out, qt_sources, repo, qt, pulled, version)

    problems, notes = verify(out, qt)
    if problems:
        raise SystemExit('Staged tree is not self-contained:\n  ' + '\n  '.join(problems))

    lines = ['7zip-gui Windows x64 standalone tree',
             'Qt version: %s' % version,
             'source Release: %s' % release,
             'source Qt: %s' % qt,
             'Qt license sources: %s' % qt_sources,
             'VC runtime source: %s' % vc_dir,
             'UCRT source: %s' % ucrt_dir,
             'app-local VC runtime files: %d, UCRT files: %d' % (
                 len(list(vc_dir.glob('*.dll'))), len(list(ucrt_dir.glob('*.dll')))),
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
    print('  bin: %d files' % sum(1 for p in bindir.rglob('*') if p.is_file()))
    print('  share: %d files' % sum(1 for p in (out / 'share').rglob('*') if p.is_file()))
    if pulled:
        print('DEPENDENCY CLOSURE', ', '.join(p.name for p in pulled))
    print('STANDALONE DEPLOY OK: %d files, %d bytes'
          % (sum(1 for p in out.rglob('*') if p.is_file()), total))


if __name__ == '__main__':
    sys.exit(main())
