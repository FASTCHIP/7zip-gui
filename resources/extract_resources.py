#!/usr/bin/env python3
"""Extract and decode PE resources for the 7zip-gui project.

Decodes RT_ICON/RT_GROUP_ICON -> .ico, RT_DIALOG -> layout spec with control
texts, RT_STRING -> string table, RT_VERSION -> version info, RT_MANIFEST.

Resource-tree conventions verified empirically on 7zFM.exe/7zG.exe (MSVC):
  * directory header: 16 bytes, NN = u16(+12), NI = u16(+14), entries at +16
  * entry OffsetToData low-31 bits resolve relative to the .rsrc section
    start in these images (absolute RVA is tried as fallback; the target is
    structurally validated either way).

Usage: python extract_resources.py <pe-file> <outdir>
"""
import struct, os, sys, json, hashlib
from collections import Counter

RT_NAMES = {1: 'RT_CURSOR', 2: 'RT_BITMAP', 3: 'RT_ICON', 4: 'RT_MENU',
            5: 'RT_DIALOG', 6: 'RT_STRING', 9: 'RT_ACCELERATOR',
            10: 'RT_RCDATA', 11: 'RT_MESSAGE', 12: 'RT_GROUP_CURSOR',
            14: 'RT_GROUP_ICON', 16: 'RT_VERSION', 23: 'RT_HTML',
            24: 'RT_MANIFEST'}

ATOMS = {0x0080: 'BUTTON', 0x0081: 'EDIT', 0x0082: 'STATIC', 0x0083: 'LISTBOX',
         0x0084: 'SCROLLBAR', 0x0085: 'COMBOBOX'}


def u16(d, o):
    return struct.unpack_from('<H', d, o)[0]


def u32(d, o):
    return struct.unpack_from('<I', d, o)[0]


class PE:
    def __init__(self, path):
        self.data = open(path, 'rb').read()
        d = self.data
        e = u32(d, 0x3C)
        assert d[e:e + 4] == b'PE\0\0', 'not a PE'
        self.machine = u16(d, e + 4)
        nsec = u16(d, e + 6)
        optsz = u16(d, e + 20)
        opt = e + 24
        magic = u16(d, opt)
        dd = opt + (112 if magic == 0x20B else 96)
        self.rsrc_rva = u32(d, dd + 16)
        self.rsrc_size = u32(d, dd + 20)
        sec = opt + optsz
        self.sections = []
        for i in range(nsec):
            o = sec + 40 * i
            nm = d[o:o + 8].rstrip(b'\0').decode('ascii', 'replace')
            vs, va, rs, ro = struct.unpack_from('<IIII', d, o + 8)
            self.sections.append((nm, va, vs, ro, rs))
        self.rsrc_file = None
        for nm, va, vs, ro, rs in self.sections:
            if va <= self.rsrc_rva < va + max(vs, rs):
                self.rsrc_file = ro + (self.rsrc_rva - va)
        assert self.rsrc_file is not None, 'rsrc section not found'

    def rva2off(self, rva):
        for nm, va, vs, ro, rs in self.sections:
            if va <= rva < va + max(vs, rs):
                return ro + (rva - va)
        return None

    def dir_header(self, off):
        return u16(self.data, off + 12), u16(self.data, off + 14)

    def dir_entries(self, off):
        o = off
        d = self.data
        nn, ni = self.dir_header(o)
        out = []
        for i in range(nn + ni):
            eo = o + 16 + 8 * i
            key = u32(d, eo)
            noff = u32(d, eo + 4)
            if key & 0x80000000:
                so = self.rva2off(key & 0x7FFFFFFF)
                if so is None:
                    so = self.rsrc_file + (key & 0x7FFFFFFF)
                ln = u16(d, so)
                nm = d[so + 2:so + 2 + 2 * ln].decode('utf-16-le')
                out.append((('n', nm), noff))
            else:
                out.append((('i', key & 0xFFFF), noff))
        return out

    def valid_dir(self, t):
        d = self.data
        if t is None or t + 16 > len(d):
            return False
        nn, ni = self.dir_header(t)
        if not (1 <= nn + ni <= 512):
            return False
        return t + 16 + 8 * (nn + ni) <= len(d)

    def valid_data(self, t):
        d = self.data
        if t is None or t + 8 > len(d):
            return False
        rva, size = struct.unpack_from('<II', d, t)
        if not (0 < size <= 16 * 1024 * 1024):
            return False
        return self.rva2off(rva) is not None

    def resolve_entry(self, noff):
        """Return ('dir', off) or ('data', rva, size, off)."""
        d = self.data
        val = noff & 0x7FFFFFFF
        bases = [self.rsrc_file + val, self.rva2off(val)]
        leaf_flag = bool(noff & 0x80000000)
        order = (['data', 'dir'] if not leaf_flag else ['dir', 'data'])
        for kind in order:
            for t in bases:
                if t is None:
                    continue
                if kind == 'data' and self.valid_data(t):
                    rva, size = struct.unpack_from('<II', d, t)
                    return ('data', rva, size, t)
                if kind == 'dir' and self.valid_dir(t):
                    return ('dir', t)
        raise ValueError('cannot resolve entry offset %#x' % noff)


def decode_dialog(d):
    o = 0
    style, ext = u32(d, 0), u32(d, 4)
    cdit = u16(d, 8)
    x, y, cx, cy = struct.unpack_from('<hhhh', d, 10)
    o = 18
    menu = u16(d, o)
    o += 2
    font = None
    if style & 0x40:  # DS_SETFONT
        pt = u16(d, o)
        o += 2
        end = d.index(b'\0', o)
        font = '%s %.1fpt' % (d[o:end].decode('latin1'), pt / 10.0)
        o = end + 1
    res = {'style': hex(style), 'ext_style': hex(ext), 'cdit': cdit,
           'rect': [x, y, cx, cy], 'menu': menu, 'font': font, 'items': []}
    for _ in range(cdit):
        if o + 18 > len(d):
            break
        istyle = u32(d, o)
        ix, iy, icx, icy = struct.unpack_from('<hhhh', d, o + 8)
        iid = u16(d, o + 16)
        o += 18
        cls_word = u16(d, o)
        o += 2
        if cls_word == 0xFFFF:
            end = d.index(b'\0', o)
            cls = d[o:end].decode('latin1')
            o = end + 1
        else:
            cls = ATOMS.get(cls_word, 'atom:%04X' % cls_word)
        txt = ''
        tl = u16(d, o)
        o += 2
        if tl == 0xFFFF:
            ttype = d[o]
            tl2 = u16(d, o + 1)
            nb = tl2 * (2 if ttype == 1 else 1)
            raw = d[o + 3:o + 3 + nb]
            txt = raw.decode('utf-16-le' if ttype == 1 else 'latin1', 'replace')
            o += 3 + nb
        elif tl:
            txt = d[o:o + 2 * tl].decode('utf-16-le', 'replace')
            o += 2 * tl
        o = (o + 3) & ~3
        res['items'].append({'id': iid, 'style': hex(istyle),
                             'rect': [ix, iy, icx, icy], 'class': cls,
                             'text': txt})
    return res


def decode_string_table(d, base_index):
    out = {}
    o = 0
    for i in range(16):
        if o + 2 > len(d):
            break
        ln = u16(d, o)
        o += 2
        if ln == 0:
            continue
        s = d[o:o + 2 * ln].decode('utf-16-le', 'replace')
        o += 2 * ln
        out[base_index + i + 1] = s
    return out


def decode_version(d):
    res = {'fixed': {}, 'strings': {}}

    def parse(o, depth):
        vlen = u16(d, o + 2)
        vtype = u16(d, o + 4)
        klen = o + 6
        p = klen
        while p + 1 < len(d):
            if d[p] == 0 and d[p + 1] == 0 and (p - klen) % 2 == 0:
                break
            p += 1
        end = p
        key = d[klen:end].decode('utf-16-le')
        p = end + 2
        if p % 2:
            p += 1
        if key == 'VS_VERSION_INFO' and depth == 0:
            if vtype == 0 and vlen >= 52:
                ff = o + p
                vals = struct.unpack_from('<13I', d, ff)

                def ver(ms, ls):
                    return '%d.%d.%d.%d' % (ms >> 16, ms & 0xFFFF, ls >> 16, ls & 0xFFFF)
                res['fixed'] = {
                    'file_version': ver(vals[2], vals[3]),
                    'product_version': ver(vals[4], vals[5]),
                    'fileflags': hex(vals[10]), 'fileos': hex(vals[12]),
                }
            o = p + vlen
            while o + 2 <= len(d):
                wl = u16(d, o)
                if wl == 0:
                    break
                o = parse(o, depth + 1)
            return o
        if vtype == 1 and vlen > 0:
            val = d[p:p + 2 * vlen].decode('utf-16-le', 'replace')
            if key not in ('StringFileInfo', 'VarFileInfo', 'StringTable'):
                res['strings'][key] = val
        o = p + vlen
        while o + 2 <= len(d):
            wl = u16(d, o)
            if wl == 0 or o + wl > len(d):
                break
            o = parse(o, depth + 1)
        return o

    parse(0, 0)
    return res


def build_ico(group_payload, icons_by_id):
    reserved, itype, count = struct.unpack_from('<HHH', group_payload, 0)
    hdr = struct.pack('<HHH', 0, 1, count)
    entries = []
    blobs = []
    off = 6 + 16 * count
    for i in range(count):
        eo = 6 + 14 * i  # GRPICONDIRENTRY is 14 bytes (nID is WORD)
        w, h, nc, res = (group_payload[eo], group_payload[eo + 1],
                         group_payload[eo + 2], group_payload[eo + 3])
        planes, bpp, size = struct.unpack_from('<HHI', group_payload, eo + 4)
        imgid = struct.unpack_from('<H', group_payload, eo + 12)[0]
        blob = icons_by_id.get(imgid, b'')
        entries.append(struct.pack('<BBBBHHII', w if w else 0, h if h else 0,
                                   nc, res, planes, bpp, len(blob), off))
        blobs.append(blob)
        off += len(blob)
    return hdr + b''.join(entries) + b''.join(blobs)


def format_dialog(dec, name):
    out = ['# Dialog resource "%s"' % name,
           'style=%s ext=%s cdit=%d rect=%s menu=%s font=%s' %
           (dec['style'], dec['ext_style'], dec['cdit'], dec['rect'],
            dec['menu'], dec['font'])]
    for i, it in enumerate(dec['items']):
        out.append('  [%2d] id=%-6d class=%-14s rect=%-24s style=%s text=%r' %
                   (i, it['id'], it['class'], it['rect'], it['style'], it['text']))
    return '\n'.join(out)


def main():
    path, outdir = sys.argv[1], sys.argv[2]
    pe = PE(path)
    base = os.path.splitext(os.path.basename(path))[0]
    root = os.path.join(outdir, base)
    os.makedirs(root, exist_ok=True)
    manifest = {'file': os.path.basename(path),
                'sha256': hashlib.sha256(pe.data).hexdigest(),
                'machine': hex(pe.machine),
                'rsrc': {'rva': hex(pe.rsrc_rva), 'file': hex(pe.rsrc_file),
                         'size': pe.rsrc_size},
                'sections': [], 'resources': []}
    for nm, va, vs, ro, rs in pe.sections:
        manifest['sections'].append({'name': nm, 'vaddr': hex(va),
                                     'vsize': vs, 'rawsize': rs})

    def save(sub, name, data):
        dd = os.path.join(root, sub)
        os.makedirs(dd, exist_ok=True)
        fp = os.path.join(dd, name)
        with open(fp, 'wb') as f:
            f.write(data)
        return fp

    icons = {}
    groups = {}
    strings_out = {}

    def handle_leaf(keypath, lang, payload):
        t, n = keypath[0], keypath[1]
        tn = RT_NAMES.get(t[1], 'type_%s' % t[1]) if t[0] == 'i' else 'type_%s' % t[1]
        nn = str(n[1])
        rec = {'type': tn, 'type_id': t[1] if t[0] == 'i' else None,
               'name': nn,
               'lang': lang[1] if lang[0] == 'i' else lang[1],
               'bytes': len(payload),
               'sha256': hashlib.sha256(payload).hexdigest()}
        manifest['resources'].append(rec)
        tid = t[1] if t[0] == 'i' else None
        try:
            if tid == 3:
                icons.setdefault(nn, {})[int(nn) if nn.isdigit() else nn] = payload
            elif tid == 14:
                groups.setdefault(nn, {})[nn] = payload
                rec['extracted'] = save('raw', 'group_%s.bin' % nn, payload)
            elif tid == 5:
                dec = decode_dialog(payload)
                rec['extracted'] = save('dialogs', 'dialog_%s.txt' % nn,
                                        format_dialog(dec, nn).encode('utf-8'))
            elif tid == 6:
                st = decode_string_table(payload, (int(nn) - 1) * 16 if nn.isdigit() else 0)
                strings_out.update(st)
            elif tid == 16:
                v = decode_version(payload)
                rec['version'] = v
                rec['extracted'] = save('.', 'version.json',
                                        json.dumps(v, indent=1, ensure_ascii=False).encode('utf-8'))
            elif tid == 24:
                rec['extracted'] = save('manifest', 'manifest_%s.xml' % nn, payload)
            else:
                rec['extracted'] = save('raw', '%s_%s.bin' % (tn, nn), payload)
        except Exception as ex:
            rec['error'] = repr(ex)
            try:
                rec['extracted'] = save('raw', '%s_%s_err.bin' % (tn, nn), payload)
            except Exception:
                pass

    def walk(off, keypath):
        for key, noff in pe.dir_entries(off):
            r = pe.resolve_entry(noff)
            if r[0] == 'data':
                _, rva, size, _t = r
                fo = pe.rva2off(rva)
                handle_leaf(keypath, key, pe.data[fo:fo + size])
            else:
                walk(r[1], keypath + [key])

    for key, noff in pe.dir_entries(pe.rsrc_file):
        r = pe.resolve_entry(noff)
        if r[0] == 'dir':
            walk(r[1], [key])
        else:
            _, rva, size, _t = r
            fo = pe.rva2off(rva)
            handle_leaf([key, ('i', 0), ('i', 0)], ('i', 0), pe.data[fo:fo + size])

    for gid, payloads in groups.items():
        for name, gpayload in payloads.items():
            try:
                ico = build_ico(gpayload, icons.get(gid, {}))
                fp = save('icons', 'group_%s.ico' % name, ico)
                for rec in manifest['resources']:
                    if rec.get('type') == 'RT_GROUP_ICON' and rec['name'] == name:
                        rec['extracted'] = fp
            except Exception as ex:
                print('ico fail', name, ex)

    if strings_out:
        lines = ['%d\t%s' % (i, strings_out[i]) for i in sorted(strings_out)]
        save('strings', 'string_table.txt', '\n'.join(lines).encode('utf-8'))

    with open(os.path.join(root, 'manifest.json'), 'w', encoding='utf-8') as f:
        json.dump(manifest, f, indent=1, ensure_ascii=False)

    print('== %s ==' % os.path.basename(path))
    c = Counter(r['type'] for r in manifest['resources'])
    for k, v in sorted(c.items()):
        print('  %-18s x%d' % (k, v))
    for r in manifest['resources']:
        if r.get('error'):
            print('  ERR %s/%s: %s' % (r['type'], r['name'], r['error']))
    print('  -> %s' % root)


if __name__ == '__main__':
    main()
