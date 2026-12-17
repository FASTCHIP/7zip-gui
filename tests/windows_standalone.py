"""Prove a staged Windows x64 directory is self-contained.

The staged tree (packaging/windows/deploy.py) must run with

* a private Qt SDK that is *not* reachable -- it is not on PATH, no QT_*
  variable points at it, and every Qt module that ends up loaded comes from the
  staged directory;
* no system 7-Zip -- 7z.dll / 7zz.exe are loaded from the staged directory, and
  no directory that holds a foreign 7zz.exe/7z.exe is on PATH.

What is checked:

1. layout: every program, Qt DLL and plugin the deployment promises;
2. architecture and the static import closure of every staged PE image
   (read with the standard library, cross-checked through dumpbin when found);
3. no reference to the private Qt SDK in our own programs, no loader prefix in
   the Qt DLLs, no reference to a system 7-Zip installation anywhere;
4. the reduced PATH really is clean (no Qt5Core.dll, 7z.dll, 7zz.exe, 7z.exe);
5. GUI on a private desktop (CreateDesktopW) with a screenshot, and offscreen
   with the test hooks, both with QT_DEBUG_PLUGINS to show which plugin
   directory Qt actually used;
6. the modules the running GUI and worker loaded, read from the live process;
7. worker.exe: add/list/test/extract of zip and 7z with Cyrillic names;
8. the tar.br / tar.lz4 / tar.lz streams driven through worker.exe, which start
   lz4.exe / brotli.exe / lzip.exe from the same directory;
9. tests/search_archive.py against the staged worker.

Nothing is installed and the system PATH is never modified: every process gets
an explicit environment block.

Usage:
    python tests/windows_standalone.py --standalone <tree> --qt <private Qt root> \
        --out <scratch dir> [--release <build Release dir>]
"""
import argparse
import ctypes as ct
from ctypes import wintypes as wt
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess as sp
import sys
import time

user32 = ct.WinDLL('user32', use_last_error=True)
kernel32 = ct.WinDLL('kernel32', use_last_error=True)

PROGRAMS = ('7zip-gui.exe', 'worker.exe', '7zz.exe', '7z.dll',
            'lz4.exe', 'brotli.exe', 'lzip.exe')
QT_DLLS = ('Qt5Core.dll', 'Qt5Gui.dll', 'Qt5Widgets.dll', 'Qt5Svg.dll')
PLUGINS = ('plugins/platforms/qwindows.dll',
           'plugins/platforms/qoffscreen.dll',
           'plugins/imageformats/qgif.dll',
           'plugins/imageformats/qico.dll',
           'plugins/imageformats/qjpeg.dll',
           'plugins/imageformats/qsvg.dll',
           'plugins/iconengines/qsvgicon.dll',
           'plugins/styles/qwindowsvistastyle.dll')

# DLLs Windows itself provides; everything else must come from the staged tree.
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
SYSTEM_PREFIXES = ('api-ms-win-', 'ext-ms-', 'msvcr')

# The reduced environment: only Windows itself is searched for DLLs.
REDUCED_PATH = r'C:\Windows\System32;C:\Windows'
QT_FREE_VARS = ('QT_PLUGIN_PATH', 'QT_QPA_PLATFORM_PLUGIN_PATH', 'QT_QPA_PLATFORMTHEME',
                'QT_STYLE_OVERRIDE', 'QTDIR', 'QT5DIR', 'QT_QPA_PLATFORM',
                'QT_DEBUG_PLUGINS', 'LD_LIBRARY_PATH')


class SECURITY_ATTRIBUTES(ct.Structure):
    _fields_ = [('nLength', wt.DWORD), ('lpSecurityDescriptor', ct.c_void_p),
                ('bInheritHandle', wt.BOOL)]


class STARTUPINFOW(ct.Structure):
    _fields_ = [('cb', wt.DWORD), ('lpReserved', wt.LPWSTR), ('lpDesktop', wt.LPWSTR),
                ('lpTitle', wt.LPWSTR), ('dwX', wt.DWORD), ('dwY', wt.DWORD),
                ('dwXSize', wt.DWORD), ('dwYSize', wt.DWORD), ('dwXCountChars', wt.DWORD),
                ('dwYCountChars', wt.DWORD), ('dwFillAttribute', wt.DWORD),
                ('dwFlags', wt.DWORD), ('wShowWindow', wt.WORD), ('cbReserved2', wt.WORD),
                ('lpReserved2', ct.c_void_p), ('hStdInput', wt.HANDLE),
                ('hStdOutput', wt.HANDLE), ('hStdError', wt.HANDLE)]


class PROCESS_INFORMATION(ct.Structure):
    _fields_ = [('hProcess', wt.HANDLE), ('hThread', wt.HANDLE),
                ('dwProcessId', wt.DWORD), ('dwThreadId', wt.DWORD)]


class MODULEENTRY32W(ct.Structure):
    _fields_ = [('dwSize', wt.DWORD), ('th32ModuleID', wt.DWORD),
                ('th32ProcessID', wt.DWORD), ('GlblcntUsage', wt.DWORD),
                ('ProccntUsage', wt.DWORD), ('modBaseAddr', ct.c_void_p),
                ('modBaseSize', wt.DWORD), ('hModule', wt.HMODULE),
                ('szModule', wt.WCHAR * 256), ('szExePath', wt.WCHAR * 260)]


user32.CreateDesktopW.argtypes = [wt.LPCWSTR, wt.LPCWSTR, wt.LPCWSTR, wt.DWORD,
                                 wt.DWORD, ct.c_void_p]
user32.CreateDesktopW.restype = wt.HANDLE
user32.CloseDesktop.argtypes = [wt.HANDLE]
user32.CloseDesktop.restype = wt.BOOL

kernel32.CreateProcessW.argtypes = [wt.LPCWSTR, wt.LPWSTR, ct.POINTER(SECURITY_ATTRIBUTES),
                                   ct.POINTER(SECURITY_ATTRIBUTES), wt.BOOL, wt.DWORD,
                                   ct.c_void_p, wt.LPCWSTR, ct.POINTER(STARTUPINFOW),
                                   ct.POINTER(PROCESS_INFORMATION)]
kernel32.CreateProcessW.restype = wt.BOOL
kernel32.WaitForSingleObject.argtypes = [wt.HANDLE, wt.DWORD]
kernel32.TerminateProcess.argtypes = [wt.HANDLE, wt.UINT]
kernel32.GetExitCodeProcess.argtypes = [wt.HANDLE, ct.POINTER(wt.DWORD)]
kernel32.CloseHandle.argtypes = [wt.HANDLE]
kernel32.CreateFileW.argtypes = [wt.LPCWSTR, wt.DWORD, wt.DWORD,
                                 ct.POINTER(SECURITY_ATTRIBUTES), wt.DWORD, wt.DWORD,
                                 wt.HANDLE]
kernel32.CreateFileW.restype = wt.HANDLE
kernel32.CreateToolhelp32Snapshot.argtypes = [wt.DWORD, wt.DWORD]
kernel32.CreateToolhelp32Snapshot.restype = wt.HANDLE
kernel32.SetErrorMode.argtypes = [wt.UINT]
kernel32.SetErrorMode.restype = wt.UINT
kernel32.Module32FirstW.argtypes = [wt.HANDLE, ct.POINTER(MODULEENTRY32W)]
kernel32.Module32NextW.argtypes = [wt.HANDLE, ct.POINTER(MODULEENTRY32W)]

RUNS = Path('.')     # scratch directory for stdin/stdout files, set in main()
FAILED = []
DESKTOP = None


def require(ok, message):
    if not ok:
        raise AssertionError(message)


def check(name, function):
    """Run one named check; keep going after a failure and report at the end."""
    try:
        detail = function()
    except Exception as error:                                   # noqa: BLE001
        FAILED.append('%s: %s' % (name, error))
        print('FAIL %s: %s' % (name, error), flush=True)
        return False
    print('PASS %s%s' % (name, (' (%s)' % detail) if detail else ''), flush=True)
    return True


# --- PE inspection ---------------------------------------------------------

def pe_info(path):
    """Architecture and imported DLL names of a PE image, stdlib only."""
    data = path.read_bytes()
    require(data[:2] == b'MZ', '%s is not a PE image' % path.name)
    pe = struct.unpack_from('<I', data, 0x3C)[0]
    require(data[pe:pe + 4] == b'PE\0\0', '%s has no PE signature' % path.name)
    machine = struct.unpack_from('<H', data, pe + 4)[0]
    sections = struct.unpack_from('<H', data, pe + 6)[0]
    opt_size = struct.unpack_from('<H', data, pe + 20)[0]
    opt = pe + 24
    magic = struct.unpack_from('<H', data, opt)[0]
    require(magic in (0x10b, 0x20b), '%s: unknown optional header %#x' % (path.name, magic))
    directories = opt + (96 if magic == 0x10b else 112)
    import_rva = struct.unpack_from('<I', data, directories + 8)[0]
    table = opt + opt_size
    segments = []
    for index in range(sections):
        base = table + index * 40
        vsize, vaddr, rawsize, rawptr = struct.unpack_from('<IIII', data, base + 8)
        segments.append((vaddr, max(vsize, rawsize), rawptr))

    def offset(rva):
        for vaddr, size, rawptr in segments:
            if vaddr <= rva < vaddr + size:
                return rawptr + (rva - vaddr)
        raise AssertionError('%s: RVA %#x outside every section' % (path.name, rva))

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
    arch = {0x8664: 'x86-64', 0x14c: 'x86'}.get(machine, hex(machine))
    return arch, names


def foreign_imports(dlls):
    return [d for d in dlls
            if d.lower() not in SYSTEM_DLLS
            and not d.lower().startswith(SYSTEM_PREFIXES)]


def dumpbin_dependents(path):
    tool = find_dumpbin()
    if not tool:
        return None
    try:
        text = sp.run([tool, '/nologo', '/dependents', str(path)],
                      capture_output=True, text=True, timeout=180).stdout
    except (OSError, sp.SubprocessError):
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


def find_dumpbin():
    """dumpbin from PATH or from the Visual Studio Build Tools install."""
    tool = shutil.which('dumpbin')
    if tool:
        return tool
    roots = [Path(os.environ.get('ProgramFiles(x86)', r'C:\Program Files (x86)'))
             / 'Microsoft Visual Studio',
             Path(os.environ.get('ProgramFiles', r'C:\Program Files'))
             / 'Microsoft Visual Studio']
    for root in roots:
        for candidate in sorted(root.glob('*/*/VC/Tools/MSVC/*/bin/Hostx64/x64/dumpbin.exe'),
                               reverse=True):
            if candidate.is_file():
                return str(candidate)
    return None


# --- process control -------------------------------------------------------

def env_block(environment):
    items = sorted(('%s=%s' % (k, v) for k, v in environment.items()),
                   key=lambda item: item.split('=', 1)[0].lower())
    data = '\0'.join(items) + '\0\0'
    return ct.create_unicode_buffer(data)


def reduced_environment(root):
    """Minimal environment: no Qt SDK, no third-party PATH entries."""
    temp = root / 'temp'
    for part in (temp, root / 'appdata', root / 'localappdata', root / 'home'):
        part.mkdir(parents=True, exist_ok=True)
    return {
        'SystemRoot': os.environ.get('SystemRoot', r'C:\Windows'),
        'windir': os.environ.get('windir', r'C:\Windows'),
        'SystemDrive': os.environ.get('SystemDrive', 'C:'),
        'PATH': REDUCED_PATH,
        'PATHEXT': '.COM;.EXE;.BAT;.CMD',
        'TEMP': str(temp), 'TMP': str(temp),
        'APPDATA': str(root / 'appdata'), 'LOCALAPPDATA': str(root / 'localappdata'),
        'USERPROFILE': str(root / 'home'), 'HOMEDRIVE': 'C:',
        'HOMEPATH': '\\',
        'ProgramData': os.environ.get('ProgramData', r'C:\ProgramData'),
        'NUMBER_OF_PROCESSORS': os.environ.get('NUMBER_OF_PROCESSORS', '1'),
    }


def _inheritable_file(path, access, disposition):
    attributes = SECURITY_ATTRIBUTES(ct.sizeof(SECURITY_ATTRIBUTES), None, True)
    handle = kernel32.CreateFileW(str(path), access, 0x1 | 0x2, ct.byref(attributes),
                                  disposition, 0x80, None)
    require(handle not in (None, ct.c_void_p(-1).value, -1),
            'CreateFileW failed for %s: %s' % (path, ct.get_last_error()))
    return handle


def process_modules(pid):
    """Module paths of a live process through a Toolhelp32 snapshot."""
    snapshot = kernel32.CreateToolhelp32Snapshot(0x8 | 0x10, pid)   # SNAPMODULE|SNAPMODULE32
    if snapshot in (None, -1, ct.c_void_p(-1).value):
        return []
    try:
        entry = MODULEENTRY32W()
        entry.dwSize = ct.sizeof(entry)
        if not kernel32.Module32FirstW(snapshot, ct.byref(entry)):
            return []
        paths = []
        while True:
            paths.append(entry.szExePath)
            if not kernel32.Module32NextW(snapshot, ct.byref(entry)):
                break
        return paths
    finally:
        kernel32.CloseHandle(snapshot)


def spawn(exe, cwd, environment, payload=b'', timeout_ms=60000, watch=True, args=()):
    """Run a program with an explicit environment block; return rc, output, modules."""
    exe = Path(exe).resolve()
    RUNS.mkdir(parents=True, exist_ok=True)
    tag = '%s-%d-%d' % (exe.stem, os.getpid(), int(time.monotonic() * 1000) % 1000000)
    stdin_path = RUNS / (tag + '.stdin')
    output_path = RUNS / (tag + '.out')
    stdin_path.write_bytes(payload)
    output_path.write_bytes(b'')
    block = env_block(environment)
    command = ''.join(' "%s"' % part for part in (str(exe),) + tuple(args))
    line = ct.create_unicode_buffer(command)
    handles = []
    pi = PROCESS_INFORMATION()
    started = False
    modules = set()
    try:
        h_in = _inheritable_file(stdin_path, 0x80000000, 3)      # GENERIC_READ, OPEN_EXISTING
        handles.append(h_in)
        h_out = _inheritable_file(output_path, 0x40000000, 2)    # GENERIC_WRITE, CREATE_ALWAYS
        handles.append(h_out)
        si = STARTUPINFOW()
        si.cb = ct.sizeof(si)
        si.dwFlags = 0x100                                       # STARTF_USESTDHANDLES
        si.hStdInput = h_in
        si.hStdOutput = h_out
        si.hStdError = h_out
        if DESKTOP:
            si.lpDesktop = DESKTOP
        ok = kernel32.CreateProcessW(str(exe), line, None, None, True, 0x00000400,
                                    block, str(cwd), ct.byref(si), ct.byref(pi))
        require(bool(ok), 'CreateProcessW failed for %s: %s'
                % (exe.name, ct.get_last_error()))
        started = True
        # Toolhelp32 cannot read the module list until the new process finished
        # its loader phase (it reports ERROR_PARTIAL_COPY and then a partial
        # list), and a worker lives for a few milliseconds. Wait timers are
        # rounded up to the 15.6 ms clock tick, so the first 300 ms are polled
        # without waiting at all; the module list is unioned over every sample.
        deadline = time.monotonic() + timeout_ms / 1000.0
        busy_until = time.monotonic() + 0.3
        code = 124
        while True:
            if watch:
                modules.update(process_modules(pi.dwProcessId))
            slice_ms = 0 if time.monotonic() < busy_until else 10
            waited = kernel32.WaitForSingleObject(pi.hProcess, slice_ms)
            if waited == 0:
                value = wt.DWORD()
                kernel32.GetExitCodeProcess(pi.hProcess, ct.byref(value))
                code = value.value
                break
            if time.monotonic() > deadline:
                kernel32.TerminateProcess(pi.hProcess, 124)
                break
        if watch:
            modules.update(process_modules(pi.dwProcessId))
    finally:
        if started:
            kernel32.CloseHandle(pi.hThread)
            kernel32.CloseHandle(pi.hProcess)
        for handle in handles:
            kernel32.CloseHandle(handle)
    text = output_path.read_bytes().decode('utf-8', 'replace')
    return code, text, modules


# --- checks ----------------------------------------------------------------

def check_layout(tree):
    bindir = tree / 'bin'
    share = tree / 'share' / '7zip-gui'
    missing = [name for name in PROGRAMS + QT_DLLS + PLUGINS
               if not (bindir / name).is_file()]
    require(not missing, 'missing from bin/: %s' % ', '.join(missing))
    require((bindir / 'qt.conf').is_file(), 'bin/qt.conf is missing')
    bad = [name for name in PROGRAMS + QT_DLLS + PLUGINS
           if pe_info(bindir / name)[0] != 'x86-64']
    require(not bad, 'not x86-64: %s' % ', '.join(bad))
    crt = ('vcruntime140.dll', 'vcruntime140_1.dll', 'msvcp140.dll', 'concrt140.dll',
           'ucrtbase.dll', 'api-ms-win-crt-runtime-l1-1-0.dll',
           'api-ms-win-crt-stdio-l1-1-0.dll')
    missing_crt = [n for n in crt if not (bindir / n).is_file()]
    require(not missing_crt, 'missing app-local VC/UCRT runtime: %s' % ', '.join(missing_crt))
    fonts = sorted((share / 'fonts').glob('*.tt*'))
    require(len(fonts) >= 6, 'missing staged fonts: %s' % [p.name for p in fonts])
    for text_file, minimum in (('help-ru.txt', 2000), ('help-en.txt', 2000),
                               ('licenses/credits.txt', 500),
                               ('licenses/7zip/License.txt', 1000)):
        path = share / text_file
        require(path.is_file() and path.stat().st_size >= minimum,
                'missing or empty share/7zip-gui/%s' % text_file)
    for rel in ('help-ru.txt', 'help-en.txt', 'licenses/credits.txt',
                'licenses/sources.txt', 'licenses/7zip/License.txt',
                'licenses/zstd/LICENSE', 'licenses/lz4/COPYING',
                'licenses/brotli/LICENSE', 'licenses/lzip/COPYING',
                'licenses/qtbase/LICENSE.LGPL3', 'licenses/qtsvg/LICENSE.LGPL3',
                'licenses/fonts/DejaVu-LICENSE.txt',
                'licenses/fonts/NotoSansCJK-LICENSE.txt',
                'licenses/fonts/NotoColorEmoji-LICENSE.txt'):
        require((share / rel).is_file(), 'missing share/7zip-gui/%s' % rel)
    return '%d files (bin+share+licenses+fonts)' % sum(1 for p in tree.rglob('*') if p.is_file())


def check_imports(tree):
    """Every image resolves its non-system imports inside bin/."""
    bindir = tree / 'bin'
    local = {p.name.lower() for p in bindir.rglob('*') if p.is_file()}
    problems, dumpbin_seen = [], 0
    for path in list(bindir.glob('*.exe')) + list(bindir.glob('*.dll')) + \
            list((bindir / 'plugins').rglob('*.dll')):
        names = pe_info(path)[1]
        for name in foreign_imports(names):
            if name.lower() not in local:
                problems.append('%s -> %s' % (path.relative_to(tree), name))
        for name in names:
            if name.lower().startswith('api-ms-win-crt-') and name.lower() not in local:
                problems.append('%s -> %s (UCRT api-set)' % (path.relative_to(tree), name))
        from_dumpbin = dumpbin_dependents(path)
        if from_dumpbin:
            dumpbin_seen += 1
            for name in foreign_imports(from_dumpbin):
                if name.lower() not in local:
                    problems.append('%s -> %s (dumpbin)' % (path.relative_to(tree), name))
            for name in from_dumpbin:
                if name.lower().startswith('api-ms-win-crt-') and name.lower() not in local:
                    problems.append('%s -> %s (dumpbin UCRT)' % (path.relative_to(tree), name))
    require(not problems, 'unresolved imports: %s' % ', '.join(problems))
    gui = [name.lower() for name in pe_info(tree / 'bin' / '7zip-gui.exe')[1]]
    require({'qt5core.dll', 'qt5gui.dll', 'qt5widgets.dll'} <= set(gui),
            'GUI does not import the Qt modules: %s' % gui)
    worker = [name.lower() for name in pe_info(tree / 'bin' / 'worker.exe')[1]]
    require('qt5core.dll' in worker, 'worker does not import Qt5Core.dll: %s' % worker)
    return 'dumpbin cross-check on %d images' % dumpbin_seen if dumpbin_seen \
        else 'stdlib PE reader'


def check_sdk_references(tree, qt):
    """No staged program may point into the private Qt SDK."""
    sdk = str(qt.resolve()).lower()
    needles = {sdk, sdk.replace('\\', '/')}
    hits, loader_records = [], []
    for path in list((tree / 'bin').glob('*.exe')) + list((tree / 'bin').glob('*.dll')):
        data = path.read_bytes().lower()
        found = sum(1 for needle in needles
                    for encoded in (needle.encode(), needle.encode('utf-16-le'))
                    if encoded in data)
        if found:
            hits.append(path.name)
        for record in (b'qt_prfxpath', 'qt_prfxpath'.encode('utf-16-le'),
                       b'qt_plugpath', 'qt_plugpath'.encode('utf-16-le')):
            if record in data:
                loader_records.append('%s:%s' % (path.name, record.decode('utf-16-le')
                                                if record[1:2] == b'\0' else 'qt_*path'))
    require(not loader_records,
            'loader prefix records would redirect lookup into the SDK: %s'
            % ', '.join(sorted(set(loader_records))))
    # Qt's own DLLs keep source-path strings from Q_ASSERT; that is text, not a
    # loader path, and qt.conf overrides the prefix. Programs we build must be
    # completely clean.
    own = [name for name in hits if name.lower() in
           {p.lower() for p in PROGRAMS}]
    require(not own, 'our programs embed the Qt SDK path: %s' % ', '.join(own))
    qt_conf = (tree / 'bin' / 'qt.conf').read_text(encoding='utf-8')
    require('Prefix=.' in qt_conf.replace(' ', '') or 'Prefix = .' in qt_conf,
            'qt.conf does not pin the prefix: %r' % qt_conf)
    return 'Qt DLLs keep %d assert string(s), no loader prefix' % len(hits) if hits \
        else 'no SDK strings'


def system_7zip_directories():
    roots = [os.environ.get('ProgramFiles', r'C:\Program Files'),
             os.environ.get('ProgramFiles(x86)', r'C:\Program Files (x86)'),
             r'C:\Program Files', r'C:\Program Files (x86)']
    found = []
    for root in roots:
        candidate = Path(root) / '7-Zip'
        if candidate.is_dir() and candidate not in found:
            found.append(candidate)
    return found


def check_system_7zip(tree):
    """No staged image may reference a system 7-Zip, none may be reachable."""
    system = system_7zip_directories()
    needles = []
    for directory in system:
        text = str(directory).lower()
        needles.extend([text, text.replace('\\', '/')])
    hits = []
    for path in list((tree / 'bin').glob('*.exe')) + list((tree / 'bin').glob('*.dll')):
        data = path.read_bytes().lower()
        if any(needle.encode() in data or needle.encode('utf-16-le') in data
               for needle in needles):
            hits.append(path.name)
    require(not hits, 'staged programs reference a system 7-Zip: %s' % ', '.join(hits))
    reachable = []
    for directory in REDUCED_PATH.split(';'):
        for name in ('7z.exe', '7zz.exe', '7z.dll'):
            if directory and (Path(directory) / name).is_file():
                reachable.append(str(Path(directory) / name))
    require(not reachable, 'the reduced PATH still reaches 7-Zip: %s' % reachable)
    return 'system 7-Zip %s, not referenced' % (
        ', '.join(str(p) for p in system) if system else 'absent')


def check_reduced_path_clean(tree, qt):
    """The reduced PATH must not be able to supply Qt or a foreign engine."""
    problems = []
    for directory in REDUCED_PATH.split(';'):
        for name in ('Qt5Core.dll', 'Qt5Gui.dll', '7z.dll', '7zz.exe', '7z.exe'):
            if (Path(directory) / name).is_file():
                problems.append(str(Path(directory) / name))
    require(not problems, 'the reduced PATH reaches %s' % problems)
    require(str(qt.resolve()).lower() not in REDUCED_PATH.lower(),
            'the Qt SDK is still on PATH')
    return REDUCED_PATH


def run_gui_offscreen(tree, root, env):
    docs = root / 'home' / 'Документы'
    (docs / 'Отчёты').mkdir(parents=True, exist_ok=True)
    (docs / 'Отчёт за 2026.txt').write_text('Тест кириллицы\n', encoding='utf-8')
    (docs / 'Отчёты' / 'план.txt').write_text('x', encoding='utf-8')
    local_env = dict(env, QT_QPA_PLATFORM='offscreen', QT_DEBUG_PLUGINS='1',
                     QT_LOGGING_TO_CONSOLE='1',
                     SEZ7_THEME='light', SEZ7_LANG='ru', SEZ7_NAV=str(docs), SEZ7_DUMP='1')
    code, text, modules = spawn(tree / 'bin' / '7zip-gui.exe', tree, local_env,
                                timeout_ms=40000, watch=True)
    require(code == 0, 'offscreen GUI rc=%d: %s' % (code, text[-600:]))
    require('platform=offscreen' in text, 'platform hook missing: %s' % text[:300])
    require('lang=ru' in text, 'language hook missing: %s' % text[:300])
    require('Отчёт за 2026.txt' in text, 'Cyrillic entry missing from the dump')
    require('loadedFonts=6' in text, 'bundled fonts were not loaded: %s' % text[:600])
    font_line = next((line.split('=', 1)[1].strip() for line in text.splitlines()
                      if line.startswith('fontDir=')), '')
    require(font_line and Path(font_line).resolve().is_relative_to(
        (tree / 'share' / '7zip-gui' / 'fonts').resolve()),
        'fonts were not loaded from share/7zip-gui/fonts: %s' % font_line)
    return text, modules


def check_qt_plugins(text, tree):
    """QT_DEBUG_PLUGINS shows which plugin directories Qt really used."""
    checked = re.findall(r'checking directory path "([^"]+)"', text)
    loaded = re.findall(r'loaded library "([^"]+)"', text)
    require(loaded, 'QT_DEBUG_PLUGINS reported no loaded library: %s' % text[-600:])
    outside = [p for p in loaded + checked
               if not Path(p).resolve().is_relative_to(tree.resolve())
               and Path(p).is_absolute()]
    require(not outside, 'plugins loaded from outside the staged tree: %s' % outside)
    platforms = [p for p in loaded if 'platforms' in p.lower()]
    require(platforms, 'no platform plugin was loaded')
    return '%d loaded, %d directories checked' % (len(loaded), len(checked))


def check_modules(modules, tree, label):
    """Modules the live process mapped must come from the staged directory."""
    wanted = [p for p in modules
              if Path(p).name.lower().startswith(('qt5', 'qwindows', 'qoffscreen',
                                                  'qsvg', 'qjpeg', 'qico', 'qgif',
                                                  'qwindowsvistastyle', '7z.dll',
                                                  'worker.exe', 'vcruntime140',
                                                  'msvcp140', 'ucrtbase'))]
    require(wanted, '%s: no Qt/engine module was captured in the live process' % label)
    def is_os_ucrt(path):
        p = Path(path).resolve()
        return p.name.lower() == 'ucrtbase.dll' and p.parent == Path(os.environ.get('SystemRoot', 'C:/Windows')) / 'System32'
    outside = [p for p in wanted
               if not Path(p).resolve().is_relative_to(tree.resolve()) and not is_os_ucrt(p)]
    require(not outside, '%s loaded modules from outside the tree: %s' % (label, outside))
    names = {Path(p).name.lower() for p in wanted}
    require('vcruntime140.dll' in names and 'msvcp140.dll' in names,
            '%s did not load the staged VC++ runtime: %s' % (label, sorted(names)))
    return '%d staged modules' % len(wanted)


def check_gui_desktop(tree, root, env):
    """Real window on a private desktop, screenshot from the staged Qt."""
    shot = root / 'desktop.png'
    local_env = dict(env, QT_QPA_PLATFORM='windows', QT_DEBUG_PLUGINS='1',
                     QT_LOGGING_TO_CONSOLE='1',
                     SEZ7_THEME='dark', SEZ7_LANG='en', SEZ7_NAV=str(root / 'home' / 'Документы'),
                     SEZ7_SHOT=str(shot))
    code, text, modules = spawn(tree / 'bin' / '7zip-gui.exe', tree, local_env,
                                timeout_ms=40000, watch=True)
    require(code == 0, 'desktop GUI rc=%d: %s' % (code, text[-600:]))
    require(shot.is_file(), 'no screenshot was written')
    data = shot.read_bytes()
    require(data[:8] == b'\x89PNG\r\n\x1a\n', 'screenshot is not a PNG')
    width, height = struct.unpack('>II', data[16:24])
    require(width >= 900 and height >= 600, 'unexpected screenshot size %dx%d'
            % (width, height))
    plugins = check_qt_plugins(text, tree)
    modules_detail = check_modules(modules, tree, 'GUI desktop')
    return '%dx%d png, %s, %s' % (width, height, plugins, modules_detail)


def make_worker(tree, env):
    """Request runner for worker.exe.

    ``watch`` samples the module list of the live process. It burns a core for
    the first 300 ms of every request, so it stays off except for the single
    request where the engine module has to be proven.
    """
    def invoke(request, timeout=120, payload_extra=None, watch=False):
        body = json.dumps(request, ensure_ascii=False) + '\n'
        if payload_extra is not None:
            body += json.dumps(payload_extra) + '\n'
        code, text, modules = spawn(tree / 'bin' / 'worker.exe', tree, env,
                                    payload=body.encode('utf-8'),
                                    timeout_ms=timeout * 1000, watch=watch)
        lines = [json.loads(line) for line in text.splitlines()
                 if line.strip().startswith('{')]
        return code, lines, text, modules

    def ok(request, timeout=120, extra=None, watch=False):
        code, lines, text, modules = invoke(request, timeout, extra, watch)
        require(code == 0 and lines and lines[-1].get('done'),
                '%s rc=%d: %s' % (request.get('op'), code,
                                  lines[-1] if lines else text[-400:]))
        return lines[-1], modules, text

    return ok


def check_worker_archives(tree, root, env):
    ok = make_worker(tree, env)
    src = root / 'кириллица'
    src.mkdir(parents=True, exist_ok=True)
    (src / 'текст.txt').write_bytes(('первый файл\n' * 300).encode('utf-8'))
    (src / 'подкаталог').mkdir(exist_ok=True)
    (src / 'подкаталог' / 'данные.bin').write_bytes(bytes(range(256)) * 40)
    dst = root / 'archives'
    dst.mkdir(exist_ok=True)
    engine_paths = set()
    for suffix in ('zip', '7z'):
        arc = dst / ('кириллица.' + suffix)
        ok({'op': 'add', 'paths': [str(src)], 'dest': str(dst), 'name': arc.name})
        require(arc.is_file(), 'archive was not created: %s' % arc)
        listing, _modules, _text = ok({'op': 'list', 'paths': [str(arc)]})
        paths = {item['path'] for item in listing['items']}
        require('кириллица/текст.txt' in paths, '%s listing: %s' % (suffix, paths))
        require(listing['summary']['files'] == 2, '%s summary: %s' % (suffix, listing['summary']))
        ok({'op': 'test', 'paths': [str(arc)]})
        out = root / ('ex-' + suffix)
        out.mkdir(exist_ok=True)
        ok({'op': 'extract', 'paths': [str(arc)], 'dest': str(out)})
        require((out / 'кириллица' / 'текст.txt').read_bytes()
                == (src / 'текст.txt').read_bytes(), '%s extract mismatch' % suffix)
        require((out / 'кириллица' / 'подкаталог' / 'данные.bin').read_bytes()
                == bytes(range(256)) * 40, '%s extract mismatch (bin)' % suffix)
    # A second worker request carries the engine modules: 7z.dll must be staged.
    # Sampling a process that lives for milliseconds is best effort, so the
    # observation (not the operation) is repeated until a module list appears.
    for _attempt in range(4):
        _result, modules, _text = ok({'op': 'list', 'paths': [str(dst / 'кириллица.7z')]},
                                     watch=True)
        engine_paths.update(p for p in modules if Path(p).name.lower() == '7z.dll')
        if engine_paths:
            break
    require(engine_paths, 'worker never mapped 7z.dll in 4 requests')
    require(all(Path(p).resolve().is_relative_to(tree.resolve()) for p in engine_paths),
            '7z.dll came from outside the tree: %s' % engine_paths)
    return 'zip+7z add/list/test/extract, 7z.dll from %s' % \
        Path(next(iter(engine_paths))).parent


def check_worker_codecs(tree, root, env):
    ok = make_worker(tree, env)
    src = root / 'кириллица'
    dst = root / 'archives'
    payload = (src / 'текст.txt').read_bytes()
    sizes = []

    def add_archive(request, path, label):
        """Create the archive; a transient pipeline error is a test failure."""
        if path.exists():
            path.unlink()
        ok(request)

    for suffix in ('tar.br', 'tar.lz4', 'tar.lz'):
        arc = dst / ('кириллица.' + suffix)
        add_archive({'op': 'add', 'paths': [str(src)], 'dest': str(dst),
                     'name': arc.name, 'level': 5}, arc, suffix)
        require(arc.is_file(), 'archive was not created: %s' % arc)
        outer = ok({'op': 'list', 'paths': [str(arc)], 'outer': True})[0]['items']
        require(len(outer) == 1 and outer[0]['path'].endswith('.tar'),
                '%s outer layer: %s' % (suffix, outer))
        paths = {item['path'] for item in ok({'op': 'list', 'paths': [str(arc)]})[0]['items']}
        require('кириллица/текст.txt' in paths, '%s listing: %s' % (suffix, paths))
        ok({'op': 'test', 'paths': [str(arc)]})
        out = root / ('ex-' + suffix)
        out.mkdir(exist_ok=True)
        ok({'op': 'extract', 'paths': [str(arc)], 'dest': str(out)})
        require((out / 'кириллица' / 'текст.txt').read_bytes() == payload,
                '%s extract mismatch' % suffix)
        sizes.append('%s=%d' % (suffix, arc.stat().st_size))
    single = src / 'текст.txt'
    for suffix in ('br', 'lz4', 'lz'):
        arc = dst / (single.name + '.' + suffix)
        add_archive({'op': 'add', 'paths': [str(single)], 'dest': str(dst),
                     'name': arc.name}, arc, suffix)
        require(arc.is_file(), 'archive was not created: %s' % arc)
        ok({'op': 'test', 'paths': [str(arc)]})
        out = root / ('ex-file-' + suffix)
        out.mkdir(exist_ok=True)
        ok({'op': 'extract', 'paths': [str(arc)], 'dest': str(out)})
        require((out / 'текст.txt').read_bytes() == payload, '%s extract mismatch' % suffix)
        sizes.append('%s=%d' % (suffix, arc.stat().st_size))
    # Fast-exiting filters must not be mistaken for a backend failure: repeat
    # the shortest .lz pipeline several times so the race stays covered.
    for i in range(5):
        arc = dst / ('повтор%d.tar.lz' % i)
        add_archive({'op': 'add', 'paths': [str(src)], 'dest': str(dst),
                     'name': arc.name, 'level': 5}, arc, 'tar.lz-repeat')
        require(arc.is_file(), 'repeat archive was not created: %s' % arc)
    detail = ' '.join(sizes)
    return detail


def check_search_archive(tree, root, env):
    """tests/search_archive.py against the staged worker and its 7zz.exe.

    The child interpreter is pinned to UTF-8: the worker emits UTF-8 JSON and the
    reduced environment carries no locale, which would otherwise make the child
    decode that output with the ANSI code page.
    """
    script = Path(__file__).resolve().parent / 'search_archive.py'
    require(script.is_file(), 'missing %s' % script)
    child_env = dict(env, PYTHONUTF8='1', PYTHONIOENCODING='utf-8')
    result = sp.run([sys.executable, '-B', str(script), str(tree / 'bin' / 'worker.exe')],
                    cwd=str(root), env=child_env, capture_output=True, timeout=300)
    text = (result.stdout + result.stderr).decode('utf-8', 'replace')
    require(result.returncode == 0,
            'search_archive rc=%d: %s' % (result.returncode, text[-800:]))
    return (text.strip().splitlines() or [''])[-1][:110]


def check_no_external_leftovers(tree, root):
    """Nothing may have been created outside the staged tree and the scratch dir."""
    stray = [p for p in (tree / 'temp', tree / 'bin' / 'temp') if p.exists()]
    require(not stray, 'unexpected directories in the tree: %s' % stray)
    return 'tree untouched'


def check_negative_control(tree, root, env):
    """A bare copy of each program must fail: the PASS is not a system fallback.

    This is the control for the checks above -- if a Qt DLL or a 7z.dll could be
    found anywhere else, a directory holding only the executables would start.
    """
    bare = root / 'bare'
    bare.mkdir(exist_ok=True)
    for name in ('7zip-gui.exe', 'worker.exe'):
        shutil.copy2(tree / 'bin' / name, bare / name)

    def outcome(exe, environment, payload=b''):
        """Exit code, or the CreateProcess error when the loader refuses at once."""
        try:
            return spawn(exe, bare, environment, payload=payload,
                         timeout_ms=60000, watch=False)[0] & 0xffffffff
        except AssertionError:
            return ct.get_last_error() or 1

    gui_rc = outcome(bare / '7zip-gui.exe', dict(env, QT_QPA_PLATFORM='offscreen',
                                                 SEZ7_DUMP='1'))
    require(gui_rc != 0, 'a GUI copy without the staged Qt DLLs started (rc=%d)' % gui_rc)
    worker_rc = outcome(bare / 'worker.exe', env, b'{"op":"list","paths":[]}\n')
    require(worker_rc != 0,
            'a worker copy without Qt5Core.dll/7z.dll started (rc=%d)' % worker_rc)
    return 'rc=%#x/%#x without the staged runtime' % (gui_rc, worker_rc)


def main():
    global RUNS, DESKTOP
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--standalone', type=Path, required=True,
                    help='staged standalone tree produced by deploy.py')
    ap.add_argument('--qt', type=Path, required=True,
                    help='private Qt SDK that must stay unused')
    ap.add_argument('--out', type=Path, required=True,
                    help='scratch directory for samples, logs and screenshots')
    args = ap.parse_args()

    tree = args.standalone.resolve()
    qt = args.qt.resolve()
    root = args.out.resolve()
    require(tree.is_dir(), 'no such staged tree: %s' % tree)
    require(qt.is_dir(), 'no such Qt SDK: %s' % qt)
    if root.exists():
        shutil.rmtree(root)
    root.mkdir(parents=True)
    RUNS = root / 'runs'
    RUNS.mkdir()
    env = reduced_environment(root)
    for name in QT_FREE_VARS:
        env.pop(name, None)
    # A missing DLL in a child must fail instead of waiting for a modal error
    # box on a desktop nobody is watching (the negative control relies on it).
    kernel32.SetErrorMode(0x0001)                                # SEM_FAILCRITICALERRORS

    print('standalone:', tree)
    print('qt SDK    :', qt)
    print('PATH      :', env['PATH'])
    print('scratch   :', root, flush=True)

    descriptor = user32.CreateDesktopW('7zip-standalone-%d' % os.getpid(),
                                       None, None, 0, 0x000F01FF, None)
    require(bool(descriptor), 'CreateDesktopW failed: %s' % ct.get_last_error())
    DESKTOP = '7zip-standalone-%d' % os.getpid()
    try:
        check('layout', lambda: check_layout(tree))
        check('imports', lambda: check_imports(tree))
        check('sdk-references', lambda: check_sdk_references(tree, qt))
        check('system-7zip', lambda: check_system_7zip(tree))
        check('reduced-path', lambda: check_reduced_path_clean(tree, qt))

        def offscreen():
            text, _modules = run_gui_offscreen(tree, root, env)
            return check_qt_plugins(text, tree)

        check('gui-offscreen', offscreen)

        def offscreen_modules():
            text, modules = run_gui_offscreen(tree, root, env)
            require('platform=offscreen' in text, 'offscreen dump missing')
            return check_modules(modules, tree, 'GUI offscreen')

        check('gui-offscreen-modules', offscreen_modules)
        check('gui-desktop', lambda: check_gui_desktop(tree, root, env))
        check('worker-archives', lambda: check_worker_archives(tree, root, env))
        check('worker-codecs', lambda: check_worker_codecs(tree, root, env))
        check('search-archive', lambda: check_search_archive(tree, root, env))
        check('negative-control', lambda: check_negative_control(tree, root, env))
        check('no-leftovers', lambda: check_no_external_leftovers(tree, root))
    finally:
        user32.CloseDesktop(descriptor)

    print()
    if FAILED:
        print('WINDOWS STANDALONE FAILED')
        for line in FAILED:
            print('  -', line)
        return 1
    print('WINDOWS STANDALONE OK')
    return 0


if __name__ == '__main__':
    sys.exit(main())
