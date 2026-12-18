"""Smoke-test the real Windows GUI on an isolated desktop and offscreen.

Requires a test build with -DSEZ7_WINDOWS_TEST_HOOKS=ON and the private Qt bin
and plugins directories. All sample files and screenshots stay in --out.
"""
import argparse
import ctypes as ct
from ctypes import wintypes as wt
import io
import os
from pathlib import Path
import shutil
import struct
import subprocess as sp
import sys
import zipfile

user32 = ct.WinDLL('user32', use_last_error=True)
kernel32 = ct.WinDLL('kernel32', use_last_error=True)
user32.CreateDesktopW.argtypes = [wt.LPCWSTR, wt.LPCWSTR, wt.LPCWSTR, wt.DWORD, wt.DWORD, wt.LPVOID]
user32.CreateDesktopW.restype = wt.HANDLE
user32.CloseDesktop.argtypes = [wt.HANDLE]
user32.CloseDesktop.restype = wt.BOOL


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


kernel32.CreateProcessW.argtypes = [wt.LPCWSTR, wt.LPWSTR, wt.LPVOID, wt.LPVOID, wt.BOOL,
                                    wt.DWORD, wt.LPVOID, wt.LPCWSTR,
                                    ct.POINTER(STARTUPINFOW), ct.POINTER(PROCESS_INFORMATION)]
kernel32.CreateProcessW.restype = wt.BOOL
kernel32.WaitForSingleObject.argtypes = [wt.HANDLE, wt.DWORD]
kernel32.TerminateProcess.argtypes = [wt.HANDLE, wt.UINT]
kernel32.GetExitCodeProcess.argtypes = [wt.HANDLE, ct.POINTER(wt.DWORD)]
kernel32.CloseHandle.argtypes = [wt.HANDLE]


def require(ok, message):
    if not ok:
        raise SystemExit(message)


def xl(path):
    """Extended-length form of a Windows path for fixtures past MAX_PATH."""
    text = os.path.abspath(str(path))
    if text.startswith('\\\\?\\'):
        return text
    return '\\\\?\\' + text.replace('/', '\\')


def png_size(path):
    data = path.read_bytes()
    require(data[:8] == b'\x89PNG\r\n\x1a\n' and data[12:16] == b'IHDR', f'Not PNG: {path}')
    return struct.unpack('>II', data[16:24])


def run_desktop(exe, cwd, env, timeout_ms=20000):
    name = f'z-zip-test-{os.getpid()}'
    desk = user32.CreateDesktopW(name, None, None, 0, 0x000F01FF, None)
    require(bool(desk), f'CreateDesktopW failed: {ct.get_last_error()}')
    try:
        si = STARTUPINFOW()
        si.cb = ct.sizeof(si)
        si.lpDesktop = name
        saved = {k: os.environ.get(k) for k in env}
        os.environ.update(env)
        try:
            pi = PROCESS_INFORMATION()
            cmd = ct.create_unicode_buffer('"' + str(exe) + '"')
            ok = kernel32.CreateProcessW(str(exe), cmd, None, None, False, 0x08000000,
                                         None, str(cwd), ct.byref(si), ct.byref(pi))
        finally:
            for k, v in saved.items():
                if v is None:
                    os.environ.pop(k, None)
                else:
                    os.environ[k] = v
        require(bool(ok), f'CreateProcessW failed: {ct.get_last_error()}')
        try:
            waited = kernel32.WaitForSingleObject(pi.hProcess, timeout_ms)
            if waited != 0:
                kernel32.TerminateProcess(pi.hProcess, 124)
                return 124
            code = wt.DWORD()
            kernel32.GetExitCodeProcess(pi.hProcess, ct.byref(code))
            return code.value
        finally:
            kernel32.CloseHandle(pi.hThread)
            kernel32.CloseHandle(pi.hProcess)
    finally:
        user32.CloseDesktop(desk)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--exe', type=Path, required=True)
    ap.add_argument('--out', type=Path, required=True)
    ap.add_argument('--qt-bin', type=Path, required=True)
    ap.add_argument('--qt-plugins', type=Path, required=True)
    args = ap.parse_args()
    root = args.out.resolve()
    root.mkdir(parents=True, exist_ok=False)
    exe = args.exe.resolve()
    require(exe.is_file(), f'Missing GUI executable: {exe}')
    home = root / 'home'
    docs = home / 'Документы'
    (docs / 'Отчёты').mkdir(parents=True)
    (docs / 'Отчёт за 2026.txt').write_text('Тест кириллицы\n', encoding='utf-8')
    (docs / 'Отчёты' / 'план.txt').write_text('x', encoding='utf-8')
    # A real .docx inside a ZIP for the no-LibreOffice scenario: opening the
    # archive must list its office member without launching an office suite.
    docx_bytes = io.BytesIO()
    with zipfile.ZipFile(docx_bytes, 'w') as archive:
        archive.writestr('[Content_Types].xml',
                         '<?xml version="1.0" encoding="UTF-8"?><Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"/>')
        archive.writestr('word/document.xml',
                         '<?xml version="1.0" encoding="UTF-8"?><w:document xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main"><w:body><w:p><w:r><w:t>Тест</w:t></w:r></w:p></w:body></w:document>')
    office_zip = docs / 'офис.zip'
    with zipfile.ZipFile(office_zip, 'w') as archive:
        archive.writestr('документ.docx', docx_bytes.getvalue())
    # A directory deeper than MAX_PATH with a Cyrillic/spaced name.
    long_dir = str(docs / 'длинный путь')
    depth = 0
    while len(long_dir) < 270:
        long_dir = os.path.join(long_dir, 'каталог с пробелом %02d' % depth)
        depth += 1
    os.makedirs(xl(long_dir), exist_ok=True)
    long_file = 'длинный файл.txt'
    with open(xl(os.path.join(long_dir, long_file)), 'w', encoding='utf-8') as handle:
        handle.write('длинный путь')
    require(len(long_dir) > 260, 'long path fixture is only %d chars' % len(long_dir))
    base = dict(os.environ, PATH=str(args.qt_bin.resolve()) + os.pathsep + os.environ['PATH'],
                QT_PLUGIN_PATH=str(args.qt_plugins.resolve()),
                APPDATA=str(root / 'appdata'), LOCALAPPDATA=str(root / 'localappdata'),
                TEMP=str(root / 'temp'), TMP=str(root / 'temp'))
    (root / 'appdata').mkdir()
    (root / 'localappdata').mkdir()
    (root / 'temp').mkdir()
    nav = str(docs)
    for theme, lang in [('light', 'ru'), ('dark', 'en')]:
        for platform in ('offscreen',):
            env = dict(base, QT_QPA_PLATFORM=platform, SEZ7_THEME=theme, SEZ7_LANG=lang,
                       SEZ7_NAV=nav, SEZ7_DUMP='1')
            env.pop('SEZ7_SHOT', None)
            proc = sp.run([str(exe)], cwd=str(exe.parent), env=env, capture_output=True,
                          timeout=25)
            text = (proc.stdout + proc.stderr).decode('utf-8', 'replace')
            require(proc.returncode == 0, f'offscreen {theme}/{lang} rc={proc.returncode}')
            require(f'lang={lang}' in text and 'platform=offscreen' in text,
                    f'offscreen hooks mismatch {theme}/{lang}: {text[:200]}')
            require('Отчёт за 2026.txt' in text, 'Cyrillic entry missing in offscreen dump')
            print('offscreen', theme, lang, 'PASS')
        env = dict(base, QT_QPA_PLATFORM='windows', SEZ7_THEME=theme, SEZ7_LANG=lang,
                   SEZ7_NAV=nav, SEZ7_SHOT=str(root / f'win-{theme}-{lang}.png'))
        code = run_desktop(exe, exe.parent, env)
        require(code == 0, f'isolated desktop {theme}/{lang} rc={code}')
        size = png_size(root / f'win-{theme}-{lang}.png')
        require(size[0] >= 900 and size[1] >= 600, f'Unexpected screenshot size: {size}')
        print('isolated desktop', theme, lang, 'PASS', size)

    # Long paths in the real GUI: SEZ7_NAV must list the entry beyond MAX_PATH.
    env = dict(base, QT_QPA_PLATFORM='offscreen', SEZ7_THEME='light', SEZ7_LANG='ru',
               SEZ7_NAV=long_dir, SEZ7_DUMP='1')
    env.pop('SEZ7_SHOT', None)
    proc = sp.run([str(exe)], cwd=str(exe.parent), env=env, capture_output=True, timeout=30)
    text = (proc.stdout + proc.stderr).decode('utf-8', 'replace')
    require(proc.returncode == 0, f'long path rc={proc.returncode}: {text[:400]}')
    require(long_file in text, f'long path entry missing from GUI dump: {text[-800:]}')
    require('entries=1' in text, f'long path did not settle with one entry: {text[-800:]}')
    print('long path', len(long_dir), 'chars PASS')

    # No-LibreOffice scenario: a ZIP holding a .docx opens as an ordinary
    # archive and its members are listed even when libreoffice/soffice are absent.
    office_tools = [name for name in ('libreoffice', 'soffice') if shutil.which(name)]
    env = dict(base, QT_QPA_PLATFORM='offscreen', SEZ7_THEME='light', SEZ7_LANG='ru',
               SEZ7_NAV=str(office_zip), SEZ7_DUMP='1', SEZ7_WAIT_JOB='1')
    env.pop('SEZ7_SHOT', None)
    proc = sp.run([str(exe)], cwd=str(exe.parent), env=env, capture_output=True, timeout=30)
    text = (proc.stdout + proc.stderr).decode('utf-8', 'replace')
    require(proc.returncode == 0, f'no-LibreOffice docx rc={proc.returncode}: {text[:400]}')
    require('документ.docx' in text,
            f'docx member missing without LibreOffice: {text[-800:]}')
    require('listed=1' in text, f'docx archive did not open: {text[-800:]}')
    print('no-LibreOffice docx PASS (office tools on PATH: %r)' % (office_tools or 'none'))
    print('WINDOWS GUI SMOKE OK')


if __name__ == '__main__':
    main()
