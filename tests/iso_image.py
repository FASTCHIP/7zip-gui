import binascii
import json
import mmap
import os
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

exe = str(Path(sys.argv[1]).resolve())
for extra in ('C:/Users/fastchip/AppData/Local/hermes/cache/scratch/pydeps',):
    if Path(extra).is_dir() and extra not in sys.path:
        sys.path.insert(0, extra)
try:
    import pycdlib
except Exception:  # pragma: no cover - optional reference reader
    pycdlib = None

BLOCK = 2048


def invoke(req):
    p = subprocess.run([exe], input=json.dumps(req, ensure_ascii=False) + '\n', text=True,
                       capture_output=True, encoding='utf-8', timeout=600)
    assert p.stdout and p.returncode in (0, 1), (p.returncode, p.stderr, p.stdout[:400])
    result = json.loads(p.stdout.splitlines()[-1])
    if 'error' in result:
        raise ValueError(result['error'])
    assert result.get('done') and p.returncode == 0, (p.returncode, result)
    return result


def expect_error(req, code):
    try:
        invoke(req)
    except ValueError as exc:
        assert str(exc) == code, (str(exc), code)
    else:
        raise AssertionError('expected error %r' % code)


# ---------------------------------------------------------------------------
# UDF 1.02 structure validator (independent of pycdlib and of 7-Zip)
# ---------------------------------------------------------------------------

def udf_tag(block, expect_id=None, expect_loc=None, expect_crclen=None):
    ident, ver, csum, res, serial, crc, crclen, loc = struct.unpack_from('<HHBBHHHL', block, 0)
    assert ver == 2 and res == 0, (ver, res)
    assert (sum(block[:16]) - block[4]) % 256 == csum, 'tag checksum'
    assert crclen >= 16 and 16 + crclen <= len(block), crclen
    if expect_crclen is not None:
        assert crclen == expect_crclen, (crclen, expect_crclen)
    assert binascii.crc_hqx(block[16:16 + crclen], 0) == crc, 'tag crc'
    if expect_id is not None:
        assert ident == expect_id, (ident, expect_id)
    if expect_loc is not None:
        assert loc == expect_loc, (loc, expect_loc)
    return ident, loc, crclen


def udf_dstring(raw):
    n = raw[-1]
    data = raw[:n]
    if data[0] == 8:
        return data[1:].decode('latin-1')
    assert data[0] == 16, data[0]
    return data[1:].decode('utf-16_be')


def udf_fi_name(fi):
    assert fi and fi[0] in (8, 16)
    if fi[0] == 8:
        return fi[1:].decode('latin-1')
    return fi[1:].decode('utf-16_be')


def udf_parse_fe(block, rel):
    ident, loc, crclen = udf_tag(block, 261, rel)
    icb = block[16:36]
    ftype = icb[11]
    flags = struct.unpack_from('<H', icb, 18)[0]
    parent_rel = struct.unpack_from('<L', icb, 12)[0]
    assert flags & 7 == 0, flags
    info_len = struct.unpack_from('<Q', block, 56)[0]
    lbr = struct.unpack_from('<Q', block, 64)[0]
    ea_len, ad_len = struct.unpack_from('<LL', block, 168)
    assert ea_len == 0 and ad_len % 8 == 0, (ea_len, ad_len)
    ads = []
    for off in range(176, 176 + ad_len, 8):
        raw_len, pos = struct.unpack_from('<LL', block, off)
        assert raw_len >> 30 == 0, 'extent type must be recorded and allocated'
        ads.append((raw_len & 0x3FFFFFFF, pos))
    assert sum(length for length, _ in ads) == info_len, (ads, info_len)
    assert crclen == 160 + ad_len, (crclen, ad_len)
    return dict(type=ftype, info_len=info_len, lbr=lbr, ads=ads, parent_rel=parent_rel)


def verify_udf(data, expected, total_blocks):
    """Validate every UDF descriptor and walk the tree; `expected` maps
    UDF-relative paths ('/a/b.txt') to bytes (checked) or int (size only)."""
    assert len(data) == total_blocks * BLOCK and len(data) % BLOCK == 0
    anchor = data[256 * BLOCK:257 * BLOCK]
    udf_tag(anchor, 2, 256, 496)
    assert struct.unpack_from('<LLLL', anchor, 16) == (32768, 32, 32768, 48)
    end_anchor = data[(total_blocks - 1) * BLOCK:]
    udf_tag(end_anchor, 2, total_blocks - 1, 496)
    assert anchor[16:32] == end_anchor[16:32], 'anchors disagree'

    ids = [udf_tag(data[(32 + i) * BLOCK:(33 + i) * BLOCK], None, 32 + i, 496)[0] for i in range(6)]
    assert ids == [1, 4, 5, 6, 7, 8], ids
    rids = [udf_tag(data[(48 + i) * BLOCK:(49 + i) * BLOCK], None, 48 + i, 496)[0] for i in range(6)]
    assert rids == ids, rids

    pvd = data[32 * BLOCK:33 * BLOCK]
    assert udf_dstring(pvd[24:56]) == 'Z-ZIP'
    assert struct.unpack_from('<HH', pvd, 56) == (1, 1)
    assert struct.unpack_from('<HHLL', pvd, 60) == (2, 2, 1, 1)
    assert pvd[344] == 0 and pvd[345:356] == b'*Z-ZIP\x00\x00\x00\x00\x00'
    iuvd = data[33 * BLOCK:34 * BLOCK]
    assert iuvd[20] == 0 and iuvd[21:33] == b'*UDF LV Info'

    part_start = 257
    part_len = total_blocks - 1 - part_start
    pd = data[34 * BLOCK:35 * BLOCK]
    assert struct.unpack_from('<HH', pd, 20) == (1, 0)
    assert pd[24] == 2 and pd[25:31] == b'+NSR02'
    assert struct.unpack_from('<LLL', pd, 184) == (1, part_start, part_len)
    assert pd[196] == 0 and pd[197:203] == b'*Z-ZIP'

    lvd = data[35 * BLOCK:36 * BLOCK]
    assert udf_dstring(lvd[84:212]) == 'Z-ZIP'
    assert struct.unpack_from('<L', lvd, 212)[0] == 2048
    assert lvd[216] == 0 and lvd[217:236] == b'*OSTA UDF Compliant'
    assert lvd[240:243] == b'\x02\x01\x03', 'UDF revision must be 1.02'
    assert struct.unpack_from('<LL', lvd, 248) == (4096, 0)
    assert struct.unpack_from('<LL', lvd, 264) == (6, 1)
    assert lvd[440:446] == b'\x01\x06\x01\x00\x00\x00', lvd[440:446]
    assert struct.unpack_from('<LL', lvd, 432) == (4096, 64)
    udf_tag(data[36 * BLOCK:37 * BLOCK], 7, 36, 496)
    udf_tag(data[37 * BLOCK:38 * BLOCK], 8, 37, 496)

    lvid = data[64 * BLOCK:65 * BLOCK]
    udf_tag(lvid, 9, 64, 496)
    assert struct.unpack_from('<L', lvid, 28)[0] == 1
    assert struct.unpack_from('<LL', lvid, 72) == (1, 46)
    assert struct.unpack_from('<L', lvid, 84)[0] == part_len
    udf_tag(data[65 * BLOCK:66 * BLOCK], 8, 65, 496)

    fsd = data[257 * BLOCK:258 * BLOCK]
    udf_tag(fsd, 256, 0, 496)
    assert struct.unpack_from('<HHLL', fsd, 28) == (3, 3, 1, 1)
    assert struct.unpack_from('<LL', fsd, 40) == (0, 0)
    assert udf_dstring(fsd[112:240]) == 'Z-ZIP' and udf_dstring(fsd[304:336]) == 'Z-ZIP'
    root_len, root_rel, root_part = struct.unpack_from('<LLH', fsd, 400)
    assert (root_len, root_part) == (2048, 0)
    assert fsd[416] == 0 and fsd[417:436] == b'*OSTA UDF Compliant'
    udf_tag(data[258 * BLOCK:259 * BLOCK], 8, 1, 496)

    found = {}
    dirs = set()

    def read_extents(ads):
        out = bytearray()
        for length, pos in ads:
            start = (part_start + pos) * BLOCK
            assert start + length <= (part_start + part_len) * BLOCK, (start, length)
            out += data[start:start + length]
        return bytes(out)

    def walk_dir(fe_rel, path, parent_fe_rel, dir_base_rel):
        fe = udf_parse_fe(data[(part_start + fe_rel) * BLOCK:(part_start + fe_rel + 1) * BLOCK], fe_rel)
        assert fe['type'] == 4 and fe['parent_rel'] == parent_fe_rel
        assert fe['lbr'] == (fe['info_len'] + BLOCK - 1) // BLOCK
        dirs.add(path or '/')
        if dir_base_rel is None:
            dir_base_rel = fe['ads'][0][1]
        blob = read_extents(fe['ads'])
        assert len(blob) == fe['info_len']
        off = 0
        parent_seen = False
        while off < len(blob):
            rec = blob[off:]
            ident, loc, crclen = udf_tag(rec, 257)
            ver, chars, len_fi = struct.unpack_from('<HBB', rec, 16)
            assert ver == 1, ver
            icb_len, icb_block, icb_part = struct.unpack_from('<LLH', rec, 20)
            assert (icb_len, icb_part) == (2048, 0)
            assert struct.unpack_from('<H', rec, 36)[0] == 0
            fi = rec[38:38 + len_fi]
            total = (38 + len_fi + 3) & ~3
            assert crclen + 16 == total, (crclen, total)
            assert loc == dir_base_rel + off // BLOCK, (loc, dir_base_rel, off)
            assert all(b == 0 for b in rec[38 + len_fi:total]), 'FID padding'
            if chars & 0x08:
                assert chars == 0x0A and len_fi == 0
                assert icb_block == (parent_fe_rel if path else fe_rel), (icb_block, parent_fe_rel)
                parent_seen = True
                off += total
                continue
            name = udf_fi_name(fi)
            child_path = path + '/' + name
            if chars & 0x02:
                assert not (chars & ~0x02)
                walk_dir(icb_block, child_path, fe_rel, None)
            else:
                assert chars == 0, hex(chars)
                child_fe = udf_parse_fe(
                    data[(part_start + icb_block) * BLOCK:(part_start + icb_block + 1) * BLOCK], icb_block)
                assert child_fe['type'] == 5 and child_fe['parent_rel'] == fe_rel
                found[child_path] = child_fe
            off += total
        assert off == len(blob)
        assert parent_seen, 'directory %s has no parent FID' % path

    walk_dir(root_rel, '', root_rel, None)

    assert set(found) == set(expected), (sorted(found), sorted(expected))
    for path, want in expected.items():
        fe = found[path]
        if isinstance(want, int):
            assert fe['info_len'] == want, (path, fe['info_len'], want)
        else:
            assert fe['info_len'] == len(want), (path, fe['info_len'], len(want))
            got = b''.join(data[(part_start + pos) * BLOCK:(part_start + pos) * BLOCK + length]
                           for length, pos in fe['ads'])
            assert got == want, path
    return found, dirs


def iso_primary_root(data):
    pvd = data[16 * BLOCK:17 * BLOCK]
    assert pvd[:7] == b'\x01CD001\x01'
    extent = struct.unpack_from('<L', pvd, 156 + 2)[0]
    size = struct.unpack_from('<L', pvd, 156 + 10)[0]
    return extent, size


def iso_dir_records(data, lba, size):
    out = []
    off = 0
    raw = data[lba * BLOCK:lba * BLOCK + size]
    while off < size:
        length = raw[off]
        if length == 0:
            off = (off // BLOCK + 1) * BLOCK
            continue
        rec = raw[off:off + length]
        extent = struct.unpack_from('<L', rec, 2)[0]
        dlen = struct.unpack_from('<L', rec, 10)[0]
        flags = rec[25]
        nlen = rec[32]
        name = rec[33:33 + nlen]
        out.append(dict(extent=extent, size=dlen, flags=flags, name=name, raw=rec))
        off += length
    return out


def expected_files(src, root_name):
    result = {}
    for path in sorted(src.rglob('*')):
        rel = path.relative_to(src)
        if path.is_file() and not path.is_symlink():
            result['/' + root_name + '/' + rel.as_posix()] = path.read_bytes()
    return result


with tempfile.TemporaryDirectory(dir=os.environ.get('SEZ7_ISO_BIG_DIR') or None) as tmp:
    root = Path(tmp)
    src = root / 'Передача'
    (src / 'Документы' / 'Подпапка').mkdir(parents=True)
    plan = src / 'План.txt'
    plan.write_text('План передачи документов в виртуальную машину.\n', encoding='utf-8')
    report = src / 'Документы' / 'Отчёт 2026.txt'
    report.write_text('Отчёт за 2026 год.\n', encoding='utf-8')
    data = src / 'Документы' / 'Подпапка' / 'данные.bin'
    data.write_bytes(bytes(range(256)) * 1000)
    empty = src / 'Пустой.txt'
    empty.write_bytes(b'')
    long_name = src / 'Очень длинное имя документа для проверки Joliet 2026.txt'
    long_name.write_text('long name\n', encoding='utf-8')

    dst = root / 'out'
    dst.mkdir()
    res = invoke({'op': 'iso', 'paths': [str(src)], 'dest': str(dst), 'name': 'Передача.iso'})
    iso = dst / 'Передача.iso'
    assert iso.is_file() and iso.stat().st_size > 40000, (res, iso.exists())
    assert res.get('skipped') == 0, res
    raw0 = iso.read_bytes()

    # --- Hybrid layout: ISO 9660 descriptors, then the UDF recognition sequence.
    assert raw0[16 * BLOCK:16 * BLOCK + 7] == b'\x01CD001\x01'
    assert raw0[17 * BLOCK:17 * BLOCK + 7] == b'\x02CD001\x01'
    assert raw0[18 * BLOCK] == 255 and raw0[18 * BLOCK + 1:18 * BLOCK + 6] == b'CD001'
    assert raw0[19 * BLOCK:19 * BLOCK + 7] == b'\x00BEA01\x01'
    assert raw0[20 * BLOCK:20 * BLOCK + 7] == b'\x00NSR02\x01'
    assert raw0[21 * BLOCK:21 * BLOCK + 7] == b'\x00TEA01\x01'
    assert raw0[22 * BLOCK:32 * BLOCK] == bytes(10 * BLOCK)
    assert b'SP' + bytes([7, 1, 0xbe, 0xef, 0]) in raw0, 'root SUSP SP missing'
    assert b'RRIP_1991A' in raw0 and b'PX' in raw0 and b'TF' in raw0 and b'NM' in raw0, 'Rock Ridge records missing'

    total_blocks0 = len(raw0) // BLOCK
    expected0 = expected_files(src, 'Передача')
    pvd_size0 = struct.unpack_from('<L', raw0, 16 * BLOCK + 80)[0]
    assert pvd_size0 == total_blocks0, (pvd_size0, total_blocks0)
    found0, dirs0 = verify_udf(raw0, expected0, total_blocks0)
    assert dirs0 == {'/', '/Передача', '/Передача/Документы', '/Передача/Документы/Подпапка'}, dirs0
    assert found0['/Передача/Документы/Подпапка/данные.bin']['info_len'] == 256000

    # 7-Zip (the worker's reader) reads the UDF side of the hybrid image.
    items = invoke({'op': 'list', 'paths': [str(iso)]})['items']
    paths = {item['path']: item for item in items}
    expected = {
        'Передача/План.txt': plan.read_bytes(),
        'Передача/Документы/Отчёт 2026.txt': report.read_bytes(),
        'Передача/Документы/Подпапка/данные.bin': data.read_bytes(),
        'Передача/Пустой.txt': b'',
        'Передача/Очень длинное имя документа для проверки Joliet 2026.txt': long_name.read_bytes(),
    }
    for name, content in expected.items():
        assert name in paths, (name, sorted(paths)[:20])
        assert paths[name]['size'] == len(content), (name, paths[name])
    invoke({'op': 'test', 'paths': [str(iso)]})
    out = root / 'extracted'
    out.mkdir()
    invoke({'op': 'extract', 'paths': [str(iso)], 'dest': str(out)})
    for name, content in expected.items():
        got = out / name
        assert got.is_file(), name
        assert got.read_bytes() == content, name

    if pycdlib is None:
        print('ISO IMAGE NOTE: pycdlib not available, reference reader checks skipped')
    else:
        # Reference reader: UDF, Joliet and Rock Ridge views of the same image.
        ref = pycdlib.PyCdlib()
        ref.open(str(iso))
        assert ref.has_udf() and ref.joliet_vd is not None and ref.rock_ridge == '1.09'
        udf_walk = {p: (d, f) for p, d, f in ref.walk(udf_path='/')}
        assert udf_walk['/Передача/Документы'] == (['Подпапка'], ['Отчёт 2026.txt']), udf_walk
        rr_walk = {p: (d, f) for p, d, f in ref.walk(rr_path='/')}
        assert set(rr_walk['/Передача'][1]) == {'План.txt', 'Пустой.txt',
                                                'Очень длинное имя документа для проверки Joliet 2026.txt'}
        joliet_walk = {p: (d, f) for p, d, f in ref.walk(joliet_path='/')}
        assert 'Отчёт 2026.txt;1' in joliet_walk['/Передача/Документы'][1], joliet_walk
        import io
        buf = io.BytesIO()
        ref.get_file_from_iso_fp(buf, udf_path='/Передача/Документы/Подпапка/данные.bin')
        assert buf.getvalue() == data.read_bytes()
        buf = io.BytesIO()
        ref.get_file_from_iso_fp(buf, rr_path='/Передача/Документы/Отчёт 2026.txt')
        assert buf.getvalue() == report.read_bytes()
        rec = ref.get_record(udf_path='/Передача/План.txt')
        assert rec.info_len == len(plan.read_bytes())
        rec = ref.get_record(rr_path='/Передача/Документы/Отчёт 2026.txt')
        assert rec.get_data_length() == len(report.read_bytes())
        ref.close()

    # --- ISO-only mode (Rock Ridge + Joliet, no UDF).
    res = invoke({'op': 'iso', 'paths': [str(src)], 'dest': str(dst), 'name': 'isoonly.iso', 'udf': False})
    assert res.get('skipped') == 0, res
    isoonly = dst / 'isoonly.iso'
    raw_iso = isoonly.read_bytes()
    assert b'BEA01' not in raw_iso and b'NSR02' not in raw_iso
    assert raw_iso[16 * BLOCK:16 * BLOCK + 7] == b'\x01CD001\x01'
    assert raw_iso[17 * BLOCK:17 * BLOCK + 7] == b'\x02CD001\x01'
    assert raw_iso[18 * BLOCK] == 255 and raw_iso[19 * BLOCK:19 * BLOCK + 4] != b'BEA0'
    iso_total = struct.unpack_from('<L', raw_iso, 16 * BLOCK + 80)[0]
    assert iso_total == len(raw_iso) // BLOCK
    if pycdlib is not None:
        ref = pycdlib.PyCdlib()
        ref.open(str(isoonly))
        assert not ref.has_udf()
        rr_walk = {p: (d, f) for p, d, f in ref.walk(rr_path='/')}
        assert rr_walk['/Передача/Документы'] == (['Подпапка'], ['Отчёт 2026.txt'])
        import io
        buf = io.BytesIO()
        ref.get_file_from_iso_fp(buf, rr_path='/Передача/Документы/Подпапка/данные.bin')
        assert buf.getvalue() == data.read_bytes()
        ref.close()
    items = invoke({'op': 'list', 'paths': [str(isoonly)]})['items']
    names = {item['path'] for item in items}
    assert 'Передача/Документы/Отчёт 2026.txt' in names, sorted(names)[:10]
    invoke({'op': 'test', 'paths': [str(isoonly)]})

    # --- UDF-only mode (no ISO 9660 descriptors).
    res = invoke({'op': 'iso', 'paths': [str(src)], 'dest': str(dst), 'name': 'udfonly.iso', 'iso9660': False})
    assert res.get('skipped') == 0, res
    udfonly = dst / 'udfonly.iso'
    raw_udf = udfonly.read_bytes()
    assert raw_udf[16 * BLOCK:16 * BLOCK + 7] == b'\x00BEA01\x01'
    assert raw_udf[17 * BLOCK:17 * BLOCK + 7] == b'\x00NSR02\x01'
    assert raw_udf[18 * BLOCK:18 * BLOCK + 7] == b'\x00TEA01\x01'
    assert b'CD001' not in raw_udf, 'UDF-only image must not carry ISO 9660 descriptors'
    verify_udf(raw_udf, expected0, len(raw_udf) // BLOCK)
    items = invoke({'op': 'list', 'paths': [str(udfonly)]})['items']
    names = {item['path'] for item in items}
    assert 'Передача/Документы/Подпапка/данные.bin' in names, sorted(names)[:10]
    invoke({'op': 'test', 'paths': [str(udfonly)]})
    if pycdlib is not None:
        ref = pycdlib.PyCdlib()
        try:
            ref.open(str(udfonly))
        except Exception:
            pass  # pycdlib requires an ISO 9660 PVD; UDF-only images are valid without one
        else:
            raise AssertionError('pycdlib unexpectedly accepted a UDF-only image')

    # --- El Torito boot image (BIOS and EFI), boot record at sector 17.
    boot_file = root / 'BOOT.BIN'
    boot_bytes = b'BOOTIMAGE!' + bytes(range(256)) * 9  # 2311 bytes -> 5 virtual sectors
    boot_file.write_bytes(boot_bytes)
    for platform in ('bios', 'efi'):
        name = 'boot-%s.iso' % platform
        res = invoke({'op': 'iso', 'paths': [str(src)], 'dest': str(dst), 'name': name,
                      'boot': str(boot_file), 'bootPlatform': platform})
        assert res.get('skipped') == 0, res
        boot_iso = (dst / name).read_bytes()
        blocks = len(boot_iso) // BLOCK
        assert boot_iso[16 * BLOCK:16 * BLOCK + 7] == b'\x01CD001\x01'
        br = boot_iso[17 * BLOCK:18 * BLOCK]
        assert br[:7] == b'\x00CD001\x01' and br[7:30] == b'EL TORITO SPECIFICATION'
        assert boot_iso[18 * BLOCK:18 * BLOCK + 7] == b'\x02CD001\x01'
        assert boot_iso[19 * BLOCK] == 255 and boot_iso[19 * BLOCK + 1:19 * BLOCK + 6] == b'CD001'
        assert boot_iso[20 * BLOCK:20 * BLOCK + 7] == b'\x00BEA01\x01'
        assert boot_iso[22 * BLOCK:22 * BLOCK + 7] == b'\x00TEA01\x01'
        cat_lba = struct.unpack_from('<L', br, 71)[0]
        cat = boot_iso[cat_lba * BLOCK:(cat_lba + 1) * BLOCK]
        assert cat[0] == 1 and cat[30:32] == b'\x55\xaa'
        assert sum(struct.unpack_from('<16H', cat, 0)) % 65536 == 0, 'validation checksum'
        assert cat[1] == (0xEF if platform == 'efi' else 0x00), cat[1]
        entry = cat[32:64]
        assert entry[0] == 0x88 and entry[1] == 0, (entry[0], entry[1])  # bootable, no emulation
        sector_count, load_rba = struct.unpack_from('<HL', entry, 6)
        assert sector_count == (len(boot_bytes) + 511) // 512, sector_count
        assert load_rba * BLOCK + len(boot_bytes) <= len(boot_iso)
        assert boot_iso[load_rba * BLOCK:load_rba * BLOCK + len(boot_bytes)] == boot_bytes
        verify_udf(boot_iso, expected0, blocks)
        invoke({'op': 'list', 'paths': [str(dst / name)]})
        if pycdlib is not None:
            ref = pycdlib.PyCdlib()
            ref.open(str(dst / name))
            assert len(ref.brs) == 1 and ref.brs[0].boot_system_identifier[:23] == b'EL TORITO SPECIFICATION'
            e = ref.eltorito_boot_catalog.initial_entry
            assert e.boot_indicator == 0x88 and e.boot_media_type == 0
            assert e.sector_count == sector_count and e.load_rba == load_rba
            assert ref.eltorito_boot_catalog.validation_entry.platform_id == (0xEF if platform == 'efi' else 0)
            ref.close()

    # ISO-only + boot: no UDF recognition sequence, descriptors shift as well.
    res = invoke({'op': 'iso', 'paths': [str(src)], 'dest': str(dst), 'name': 'boot-noiso.iso',
                  'udf': False, 'boot': str(boot_file)})
    raw_boot = (dst / 'boot-noiso.iso').read_bytes()
    assert raw_boot[17 * BLOCK:17 * BLOCK + 7] == b'\x00CD001\x01'
    assert raw_boot[18 * BLOCK:18 * BLOCK +7] == b'\x02CD001\x01'
    assert raw_boot[19 * BLOCK] == 255
    assert b'BEA01' not in raw_boot

    # --- A directory whose UDF File Identifiers span several logical blocks.
    bulk_src = root / 'bulk-src'
    (bulk_src / 'много файлов').mkdir(parents=True)
    bulk_expected = {}
    for i in range(48):
        nm = 'файл с длинным названием номер %03d.txt' % i
        content = ('содержимое %d\n' % i).encode('utf-8')
        (bulk_src / 'много файлов' / nm).write_bytes(content)
        bulk_expected['/bulk-src/много файлов/' + nm] = content
    res = invoke({'op': 'iso', 'paths': [str(bulk_src)], 'dest': str(dst), 'name': 'bulk.iso'})
    assert res.get('skipped') == 0, res
    raw_bulk = (dst / 'bulk.iso').read_bytes()
    found_bulk, dirs_bulk = verify_udf(raw_bulk, bulk_expected, len(raw_bulk) // BLOCK)
    assert '/bulk-src/много файлов' in dirs_bulk
    items = invoke({'op': 'list', 'paths': [str(dst / 'bulk.iso')]})['items']
    assert sum(1 for item in items if item['path'].startswith('bulk-src/много файлов/')) == 48, len(items)
    if pycdlib is not None:
        ref = pycdlib.PyCdlib()
        ref.open(str(dst / 'bulk.iso'))
        udf_walk = {p: (d, f) for p, d, f in ref.walk(udf_path='/')}
        assert len(udf_walk['/bulk-src/много файлов'][1]) == 48, len(udf_walk['/bulk-src/много файлов'][1])
        rr_walk = {p: (d, f) for p, d, f in ref.walk(rr_path='/')}
        assert len(rr_walk['/bulk-src/много файлов'][1]) == 48
        ref.close()

    # --- Rejected requests.
    expect_error({'op': 'iso', 'paths': [str(src)], 'dest': str(dst), 'name': 'bad.iso',
                  'iso9660': False, 'udf': False}, 'format')
    expect_error({'op': 'iso', 'paths': [str(src)], 'dest': str(dst), 'name': 'bad.iso',
                  'iso9660': False, 'boot': str(boot_file)}, 'path')
    expect_error({'op': 'iso', 'paths': [str(src)], 'dest': str(dst), 'name': 'bad.iso',
                  'boot': str(root / 'missing.bin')}, 'path')
    expect_error({'op': 'iso', 'paths': [str(src)], 'dest': str(dst), 'name': 'bad.iso',
                  'bootPlatform': 'efi'}, 'format')
    expect_error({'op': 'iso', 'paths': [str(src)], 'dest': str(dst), 'name': 'bad.iso',
                  'boot': str(boot_file), 'bootPlatform': 'arm'}, 'format')
    expect_error({'op': 'iso', 'paths': [str(src)], 'dest': str(dst), 'name': 'bad.iso',
                  'udf': 'yes'}, 'format')

    # Second image: a single file, an empty selection rejection and no overwrite.
    single = root / 'single'
    single.mkdir()
    only = single / 'документ.txt'
    only.write_text('one', encoding='utf-8')
    invoke({'op': 'iso', 'paths': [str(only)], 'dest': str(dst), 'name': 'Один.iso'})
    items = invoke({'op': 'list', 'paths': [str(dst / 'Один.iso')]})['items']
    assert any(item['path'] == 'документ.txt' and item['size'] == 3 for item in items), items

    try:
        invoke({'op': 'iso', 'paths': [str(only)], 'dest': str(dst), 'name': 'Один.iso'})
    except ValueError as exc:
        assert str(exc) == 'occupied', exc
    else:
        raise AssertionError('existing ISO was overwritten')

    # --- Rock Ridge SL symlinks. Creating symlinks needs SeCreateSymbolicLinkPrivilege
    # on Windows, so this part only runs where the host permits it.
    try:
        os.symlink('План.txt', str(src / 'ссылка.txt'))
        os.symlink('/usr/share/документы/файл.txt', str(src / 'Документы' / 'абсолютная.txt'))
        symlinks_ok = True
    except (OSError, NotImplementedError, AttributeError) as exc:
        symlinks_ok = False
        print('ISO IMAGE NOTE: symlink creation not permitted on this host, Rock Ridge SL checks skipped:', exc)

    if symlinks_ok:
        res = invoke({'op': 'iso', 'paths': [str(src)], 'dest': str(dst), 'name': 'links.iso', 'udf': False})
        assert res.get('skipped') == 0, res
        links_iso = dst / 'links.iso'
        raw_links = links_iso.read_bytes()
        rel_target = 'План.txt'.encode('utf-8')
        sl_rel = b'SL' + bytes([4 + 1 + 2 + len(rel_target)]) + b'\x01' + bytes([0, 0, len(rel_target)]) + rel_target
        assert sl_rel in raw_links, 'relative SL record missing'
        abs_target = '/usr/share/документы/файл.txt'.encode('utf-8')
        abs_body = bytes([0, 8, 0, 0, len('usr'.encode())]) + b'usr'
        abs_body += bytes([0, len('share'.encode())]) + 'share'.encode()
        abs_body += bytes([0, len('документы'.encode())]) + 'документы'.encode()
        abs_body += bytes([0, len('файл.txt'.encode())]) + 'файл.txt'.encode()
        sl_abs = b'SL' + bytes([4 + len(abs_body)]) + b'\x01' + abs_body
        assert sl_abs in raw_links, 'absolute SL record missing'
        if pycdlib is not None:
            ref = pycdlib.PyCdlib()
            ref.open(str(links_iso))
            rec = ref.get_record(rr_path='/Передача/ссылка.txt')
            assert rec.rock_ridge.is_symlink(), 'pycdlib did not see the SL entry'
            assert rec.rock_ridge.symlink_path() == 'План.txt'.encode('utf-8')
            rec = ref.get_record(rr_path='/Передача/Документы/абсолютная.txt')
            assert rec.rock_ridge.symlink_path() == abs_target
            walk = {p: (d, f) for p, d, f in ref.walk(rr_path='/')}
            assert 'ссылка.txt' in walk['/Передача'][1], walk
            ref.close()
        # Hybrid images keep the symlink in the Rock Ridge trees but omit it from
        # the UDF tree (7-Zip rejects UDF symlink file entries).
        res = invoke({'op': 'iso', 'paths': [str(src)], 'dest': str(dst), 'name': 'links-hybrid.iso'})
        assert res.get('skipped') == 0, res
        raw_hybrid = (dst / 'links-hybrid.iso').read_bytes()
        assert sl_rel in raw_hybrid
        # Symlinks are absent from the UDF tree; the regular files are unchanged.
        verify_udf(raw_hybrid, expected0, len(raw_hybrid) // BLOCK)
        if pycdlib is not None:
            ref = pycdlib.PyCdlib()
            ref.open(str(dst / 'links-hybrid.iso'))
            walk = {p: (d, f) for p, d, f in ref.walk(rr_path='/')}
            assert 'ссылка.txt' in walk['/Передача'][1]
            udf_walk = {p: (d, f) for p, d, f in ref.walk(udf_path='/')}
            assert 'ссылка.txt' not in udf_walk['/Передача'][1]
            ref.close()

    # --- Files larger than 4 GiB: ISO level 3 multi-extent + UDF short_ad chain.
    if os.environ.get('SEZ7_ISO_BIG') == '1':
        big_root = root / 'big'
        big_src = big_root / 'src'
        big_src.mkdir(parents=True)
        big_size = (4 << 30) + 4096
        head = b'HEAD-BIG-FILE--'
        tail = b'-TAIL-BIG-FILE-'
        huge = big_src / 'huge.bin'
        with huge.open('wb') as f:
            f.write(head)
            f.seek(big_size - len(tail))
            f.write(tail)
        (big_src / 'small.txt').write_bytes(b'small\n')
        big_dst = big_root / 'out'
        big_dst.mkdir()
        big_expected = {'/src/huge.bin': big_size, '/src/small.txt': b'small\n'}
        for name, opts in (('big-hybrid.iso', {}), ('big-udf.iso', {'iso9660': False}),
                           ('big-iso.iso', {'udf': False})):
            res = invoke(dict({'op': 'iso', 'paths': [str(big_src)], 'dest': str(big_dst), 'name': name}, **opts))
            assert res.get('skipped') == 0, res
            path = big_dst / name
            # Map the image instead of loading 4+ GiB into memory.
            with path.open('rb') as fh:
                blob = mmap.mmap(fh.fileno(), 0, access=mmap.ACCESS_READ)
                try:
                    blocks = len(blob) // BLOCK
                    if opts.get('iso9660', True):
                        root_lba, root_size = iso_primary_root(blob)
                        recs = iso_dir_records(blob, root_lba, root_size)
                        srcdir = [r for r in recs if r['name'] == b'SRC']
                        assert len(srcdir) == 1 and srcdir[0]['flags'] & 2
                        files = iso_dir_records(blob, srcdir[0]['extent'], srcdir[0]['size'])
                        sections = [r for r in files if r['name'] == b'HUGE.BIN;1']
                        assert len(sections) == 2, [r['name'] for r in files]
                        assert sections[0]['size'] == 0xFFFFF800 and sections[0]['flags'] & 0x80
                        assert sections[1]['flags'] & 0x80 == 0
                        assert sections[0]['size'] + sections[1]['size'] == big_size
                        assert sections[1]['extent'] == sections[0]['extent'] + 0xFFFFF800 // BLOCK
                        first_off = sections[0]['extent'] * BLOCK
                        last_off = sections[1]['extent'] * BLOCK + sections[1]['size']
                        assert blob[first_off:first_off + len(head)] == head
                        assert blob[last_off - len(tail):last_off] == tail
                    if opts.get('udf', True):
                        found, dirs = verify_udf(blob, big_expected, blocks)
                        fe = found['/src/huge.bin']
                        assert fe['info_len'] == big_size
                        assert len(fe['ads']) == 5, fe['ads']
                        assert [length for length, _ in fe['ads'][:-1]] == [0x3FFFF800] * 4
                        assert sum(length for length, _ in fe['ads']) == big_size
                        start = (257 + fe['ads'][0][1]) * BLOCK
                        end = (257 + fe['ads'][-1][1]) * BLOCK + fe['ads'][-1][0]
                        assert blob[start:start + len(head)] == head
                        assert blob[end - len(tail):end] == tail
                finally:
                    blob.close()
            items = invoke({'op': 'list', 'paths': [str(path)]})['items']
            big_item = [i for i in items if i['path'].endswith('huge.bin')]
            assert len(big_item) == 1 and big_item[0]['size'] == big_size, items
            invoke({'op': 'test', 'paths': [str(path)]})
            path.unlink()
        del huge

    print('ISO IMAGE OK: entries=%d bytes=%d udf=%s' % (len(items), iso.stat().st_size, 'yes'))
