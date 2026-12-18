import json
import subprocess
import sys
import tempfile
from pathlib import Path

exe = str(Path(sys.argv[1]).resolve())


def invoke(req):
    p = subprocess.run([exe], input=json.dumps(req, ensure_ascii=False) + '\n', text=True,
                       capture_output=True, encoding='utf-8', timeout=40)
    assert p.stdout and p.returncode in (0, 1), (p.returncode, p.stderr, p.stdout[:400])
    result = json.loads(p.stdout.splitlines()[-1])
    if 'error' in result:
        raise ValueError(result['error'])
    assert result.get('done') and p.returncode == 0, (p.returncode, result)
    return result


with tempfile.TemporaryDirectory() as tmp:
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

    with iso.open('rb') as f:
        f.seek(16 * 2048)
        pvd = f.read(2048)
        svd = f.read(2048)
        term = f.read(2048)
    assert pvd[:7] == b'\x01CD001\x01', pvd[:16]
    assert svd[:7] == b'\x02CD001\x01', svd[:16]
    assert b'%/@' in svd[88:100] and b'%/E' in svd[88:100], svd[88:100]
    assert term[0] == 255 and term[1:6] == b'CD001', term[:8]
    raw = iso.read_bytes()
    assert b'SP' + bytes([7, 1, 0xbe, 0xef, 0]) in raw, 'root SUSP SP missing'
    assert b'RRIP_1991A' in raw and b'PX' in raw and b'TF' in raw and b'NM' in raw, 'Rock Ridge records missing'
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

    print('ISO IMAGE OK: entries=%d bytes=%d' % (len(items), iso.stat().st_size))
