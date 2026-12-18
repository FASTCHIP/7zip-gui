"""Probe the z-zip-shell.dll IContextMenu without launching Explorer."""
import argparse
import ctypes
import ctypes.wintypes as wt
from pathlib import Path
import sys
import tempfile
import uuid
import zipfile

user32 = ctypes.windll.user32
kernel32 = ctypes.windll.kernel32


class GUID(ctypes.Structure):
    _fields_ = [('Data1', wt.DWORD), ('Data2', wt.WORD), ('Data3', wt.WORD), ('Data4', ctypes.c_ubyte * 8)]


def guid(text):
    value = uuid.UUID(text)
    out = GUID()
    out.Data1, out.Data2, out.Data3 = value.fields[0], value.fields[1], value.fields[2]
    for index, byte in enumerate(value.bytes[8:]):
        out.Data4[index] = byte
    return out


class FORMATETC(ctypes.Structure):
    _fields_ = [('cfFormat', wt.WORD), ('ptd', ctypes.c_void_p), ('dwAspect', wt.DWORD),
                ('lindex', wt.LONG), ('tymed', wt.DWORD)]


class STGMEDIUM(ctypes.Structure):
    _fields_ = [('tymed', wt.DWORD), ('hGlobal', ctypes.c_void_p), ('pUnkForRelease', ctypes.c_void_p)]


class DROPFILES(ctypes.Structure):
    _fields_ = [('pFiles', wt.DWORD), ('pt', wt.POINT), ('fNC', wt.BOOL), ('fWide', wt.BOOL)]


class DataObj(ctypes.Structure):
    _fields_ = [('vt', ctypes.POINTER(ctypes.c_void_p)), ('paths', ctypes.py_object)]


IID_IClassFactory = guid('00000001-0000-0000-C000-000000000046')
IID_IShellExtInit = guid('000214e8-0000-0000-c000-000000000046')
IID_IContextMenu = guid('000214e4-0000-0000-c000-000000000046')
CLSID = guid('6E2B7C54-3A1D-4F8B-9C21-7D5E2A9B4C10')
HRESULT = ctypes.c_long
proto_qi = ctypes.WINFUNCTYPE(HRESULT, ctypes.c_void_p, ctypes.POINTER(GUID), ctypes.POINTER(ctypes.c_void_p))
proto_ul = ctypes.WINFUNCTYPE(wt.ULONG, ctypes.c_void_p)
proto_getdata = ctypes.WINFUNCTYPE(HRESULT, ctypes.c_void_p, ctypes.POINTER(FORMATETC), ctypes.POINTER(STGMEDIUM))
proto_notimpl = ctypes.WINFUNCTYPE(HRESULT, ctypes.c_void_p)
callbacks = []


def keep(fn_type, fn):
    cb = fn_type(fn)
    callbacks.append(cb)
    return ctypes.cast(cb, ctypes.c_void_p).value


kernel32.GlobalAlloc.restype = ctypes.c_void_p
kernel32.GlobalAlloc.argtypes = [wt.UINT, ctypes.c_size_t]
kernel32.GlobalLock.restype = ctypes.c_void_p
kernel32.GlobalLock.argtypes = [ctypes.c_void_p]
kernel32.GlobalUnlock.argtypes = [ctypes.c_void_p]


def make_vtable():
    vtable = (ctypes.c_void_p * 12)()
    vtable[0] = keep(proto_qi, lambda this, riid, out: (out.__setitem__(0, this), 0)[1] if out else -2147024809)
    vtable[1] = keep(proto_ul, lambda this: 1)
    vtable[2] = keep(proto_ul, lambda this: 0)

    def getdata(this, fmt, med):
        obj = ctypes.cast(this, ctypes.POINTER(DataObj)).contents
        if fmt.contents.cfFormat != 15:
            return -2147316576
        data = b''.join(str(p).encode('utf-16-le') + b'\x00\x00' for p in obj.paths) + b'\x00\x00'
        header = DROPFILES()
        header.pFiles = ctypes.sizeof(DROPFILES)
        header.pt = wt.POINT(0, 0)
        header.fWide = True
        holder = kernel32.GlobalAlloc(0x42, ctypes.sizeof(DROPFILES) + len(data))
        pointer = kernel32.GlobalLock(holder)
        ctypes.memmove(pointer, ctypes.byref(header), ctypes.sizeof(header))
        ctypes.memmove(pointer + ctypes.sizeof(header), data, len(data))
        kernel32.GlobalUnlock(holder)
        med.contents.tymed = 1
        med.contents.hGlobal = holder
        med.contents.pUnkForRelease = None
        return 0

    vtable[3] = keep(proto_getdata, getdata)
    for index in range(4, 12):
        vtable[index] = keep(proto_notimpl, lambda *args: -2147467263)
    return vtable


def labels_for(dll, vtable, paths):
    factory = ctypes.c_void_p()
    assert dll.DllGetClassObject(ctypes.byref(CLSID), ctypes.byref(IID_IClassFactory),
                                 ctypes.byref(factory)) == 0
    fvt = ctypes.cast(factory, ctypes.POINTER(ctypes.POINTER(ctypes.c_void_p))).contents
    create = ctypes.WINFUNCTYPE(HRESULT, ctypes.c_void_p, ctypes.c_void_p,
                                ctypes.POINTER(GUID), ctypes.POINTER(ctypes.c_void_p))(fvt[3])
    obj = DataObj()
    obj.vt = ctypes.cast(vtable, ctypes.POINTER(ctypes.c_void_p))
    obj.paths = paths
    shell = ctypes.c_void_p()
    assert create(factory, None, ctypes.byref(IID_IShellExtInit), ctypes.byref(shell)) == 0
    svt = ctypes.cast(shell, ctypes.POINTER(ctypes.POINTER(ctypes.c_void_p))).contents
    qi = ctypes.WINFUNCTYPE(HRESULT, ctypes.c_void_p, ctypes.POINTER(GUID),
                            ctypes.POINTER(ctypes.c_void_p))(svt[0])
    init = ctypes.WINFUNCTYPE(HRESULT, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p,
                              ctypes.c_void_p)(svt[3])
    ctx = ctypes.c_void_p()
    assert qi(shell, ctypes.byref(IID_IContextMenu), ctypes.byref(ctx)) == 0
    assert init(shell, None, ctypes.byref(obj), None) == 0
    cvt = ctypes.cast(ctx, ctypes.POINTER(ctypes.POINTER(ctypes.c_void_p))).contents
    query = ctypes.WINFUNCTYPE(HRESULT, ctypes.c_void_p, wt.HMENU, ctypes.c_uint, ctypes.c_uint,
                               ctypes.c_uint, ctypes.c_uint)(cvt[3])
    menu = user32.CreatePopupMenu()
    query(ctx, menu, 0, 1, 100, 0)
    sub = user32.GetSubMenu(menu, 0)
    labels = []
    if sub:
        buf = ctypes.create_unicode_buffer(512)
        for index in range(user32.GetMenuItemCount(sub)):
            user32.GetMenuStringW(sub, index, buf, 512, 0x400)
            labels.append(buf.value)
    user32.DestroyMenu(menu)
    return labels


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--dll', type=Path, required=True)
    args = ap.parse_args()
    dll = ctypes.WinDLL(str(args.dll.resolve()))
    dll.DllGetClassObject.argtypes = [ctypes.POINTER(GUID), ctypes.POINTER(GUID),
                                      ctypes.POINTER(ctypes.c_void_p)]
    dll.DllGetClassObject.restype = HRESULT
    vtable = make_vtable()
    russian = (kernel32.GetUserDefaultUILanguage() & 0x3FF) == 0x19
    here = Path(tempfile.mkdtemp(prefix='zzip-shell-'))
    archive = here / 'Образец [1].zip'
    with zipfile.ZipFile(archive, 'w') as zf:
        zf.writestr('a.txt', 'x')
    document = here / 'файл.txt'
    document.write_text('x', encoding='utf-8')
    folder = here / 'Папка & тест'
    folder.mkdir()
    part = here / 'data.001'
    part.write_bytes(b'x')

    def pick(labels, ru, en):
        return labels if labels else None

    archive_labels = labels_for(dll, vtable, [str(archive)])
    assert len(archive_labels) == 9, archive_labels
    assert any('Конвертировать архив' in label or 'Convert archive' in label for label in archive_labels), archive_labels
    assert any('Образец [1].7z' in label for label in archive_labels), archive_labels
    assert any('Образец [1].zip' in label for label in archive_labels), archive_labels
    assert any('Добавить к архиву' in label or 'Add to archive' in label for label in archive_labels), archive_labels
    extract_here = 'Распаковать здесь' if russian else 'Extract here'
    test_label = 'Проверить архив' if russian else 'Test archive'
    open_label = 'Открыть в Z-ZIP' if russian else 'Open in Z-ZIP'
    assert extract_here in archive_labels and test_label in archive_labels, archive_labels
    assert open_label == archive_labels[-1], archive_labels
    assert any('Образец [1]/' in label for label in archive_labels), archive_labels
    print('ARCHIVE MENU PASS:', archive_labels)

    file_labels = labels_for(dll, vtable, [str(document)])
    assert len(file_labels) == 3, file_labels
    assert any('файл.7z' in label for label in file_labels), file_labels
    assert any('файл.zip' in label for label in file_labels), file_labels
    assert not any('Распаковать' in label or 'Extract' in label for label in file_labels)
    print('FILE MENU PASS:', file_labels)

    folder_labels = labels_for(dll, vtable, [str(folder)])
    assert len(folder_labels) == 5, folder_labels
    assert any('Создать ISO-образ' in label or 'Create ISO image' in label for label in folder_labels), folder_labels
    assert any('Папка && тест.7z' in label for label in folder_labels), folder_labels
    assert open_label in folder_labels, folder_labels
    print('FOLDER MENU PASS:', folder_labels)

    multi = labels_for(dll, vtable, [str(document), str(folder)])
    assert len(multi) == 4 and not any('файл.' in label for label in multi), multi
    assert any('Создать ISO-образ' in label or 'Create ISO image' in label for label in multi), multi
    print('MULTI MENU PASS:', multi)

    combine = labels_for(dll, vtable, [str(part)])
    assert len(combine) == 4 and any('Объединить части' in label or 'Combine parts' in label
                                     for label in combine), combine
    print('PART MENU PASS:', combine)

    background = labels_for(dll, vtable, [])
    assert len(background) == 1 and 'Z-ZIP' in background[0], background
    print('BACKGROUND MENU PASS:', background)
    print('WINDOWS SHELL MENU OK')


if __name__ == '__main__':
    main()
