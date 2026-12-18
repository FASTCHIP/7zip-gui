import hashlib
import json
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

exe = str(Path(sys.argv[1]).resolve())


def invoke(req, expect_error=None):
    p = subprocess.run([exe], input=json.dumps(req, ensure_ascii=False) + '\n', text=True,
                       capture_output=True, encoding='utf-8', timeout=60)
    assert p.stdout and p.returncode in (0, 1), (p.returncode, p.stderr, p.stdout[:400])
    result = json.loads(p.stdout.splitlines()[-1])
    if 'error' in result:
        if expect_error is not None:
            assert result['error'] == expect_error, (result['error'], expect_error)
            return result
        raise ValueError(result['error'])
    assert expect_error is None, ('unexpected success', req)
    assert result.get('done') and p.returncode == 0, (p.returncode, result)
    return result


with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    src_dir = root / 'src'
    (src_dir / 'Документы' / 'Вложенная').mkdir(parents=True)
    (src_dir / 'План.txt').write_text('План\n', encoding='utf-8')
    (src_dir / 'Документы' / 'Отчёт.txt').write_text('Отчёт\n', encoding='utf-8')
    (src_dir / 'Документы' / 'Вложенная' / 'данные.bin').write_bytes(bytes(range(256)) * 20)

    source = root / 'source.zip'
    with zipfile.ZipFile(source, 'w', zipfile.ZIP_DEFLATED) as zf:
        for f in sorted(src_dir.rglob('*')):
            if f.is_file():
                zf.write(f, f.relative_to(src_dir).as_posix())
    source_hash = hashlib.sha256(source.read_bytes()).hexdigest()

    dst = root / 'out'
    dst.mkdir()
    res = invoke({'op': 'convert', 'paths': [str(source)], 'dest': str(dst),
                  'name': 'converted.7z', 'format': '7z', 'level': 5, 'threads': 2, 'volume': 0})
    out = dst / 'converted.7z'
    assert out.is_file() and out.stat().st_size > 100
    assert hashlib.sha256(source.read_bytes()).hexdigest() == source_hash, 'source archive changed'

    def expect_tree(archive, prefix=''):
        items = invoke({'op': 'list', 'paths': [str(archive)]})['items']
        files = {i['path']: i['size'] for i in items if not i['folder']}
        assert files.get('План.txt') == len((src_dir / 'План.txt').read_bytes()), files
        assert files.get('Документы/Отчёт.txt') == len((src_dir / 'Документы' / 'Отчёт.txt').read_bytes()), files
        assert files.get('Документы/Вложенная/данные.bin') == 5120, files
        extract = root / ('extract-' + archive.suffix.replace('.', '') + prefix)
        extract.mkdir()
        invoke({'op': 'extract', 'paths': [str(archive)], 'dest': str(extract)})
        for rel, data in [('План.txt', (src_dir / 'План.txt').read_bytes()),
                          ('Документы/Отчёт.txt', (src_dir / 'Документы/Отчёт.txt').read_bytes()),
                          ('Документы/Вложенная/данные.bin',
                           (src_dir / 'Документы/Вложенная/данные.bin').read_bytes())]:
            assert (extract / rel).read_bytes() == data, rel

    expect_tree(out, '7z')

    # Round trip 7z -> ZIP and tar.gz using the same contents.
    invoke({'op': 'convert', 'paths': [str(out)], 'dest': str(dst),
            'name': 'round.zip', 'format': 'zip', 'level': 3, 'threads': 2, 'volume': 0})
    expect_tree(dst / 'round.zip', 'zip')
    invoke({'op': 'convert', 'paths': [str(out)], 'dest': str(dst),
            'name': 'round.tar.gz', 'format': 'tar.gz', 'level': 5, 'threads': 1, 'volume': 0})
    items = invoke({'op': 'list', 'paths': [str(dst / 'round.tar.gz')]})['items']
    names = {i['path'] for i in items if not i['folder']}
    assert 'План.txt' in names and 'Документы/Отчёт.txt' in names, names

    # Existing destination is refused and the original remains untouched.
    invoke({'op': 'convert', 'paths': [str(source)], 'dest': str(dst),
            'name': 'converted.7z', 'format': '7z', 'level': 5, 'volume': 0}, expect_error='occupied')

    # Encrypted source archive is rejected before publishing anything.
    enc_folder = root / 'enc'
    enc_folder.mkdir()
    (enc_folder / 'secret.txt').write_text('secret', encoding='utf-8')
    invoke({'op': 'add', 'paths': [str(enc_folder)], 'dest': str(dst), 'name': 'enc.7z',
            'format': '7z', 'level': 5, 'threads': 2, 'volume': 0, 'password': 'pass-123', 'hideNames': True})
    invoke({'op': 'convert', 'paths': [str(dst / 'enc.7z')], 'dest': str(dst),
            'name': 'from-enc.7z', 'format': '7z', 'level': 5, 'volume': 0}, expect_error='encrypted')
    assert not (dst / 'from-enc.7z').exists()

    # Multi-volume naming is rejected by the convert operation.
    part = root / 'parts.zip.001'
    part.write_bytes(b'PK-part')
    invoke({'op': 'convert', 'paths': [str(part)], 'dest': str(dst),
            'name': 'from-part.7z', 'format': '7z', 'level': 5, 'volume': 0}, expect_error='volume')

    # Empty archive: refused rather than creating a meaningless output.
    empty = root / 'empty.zip'
    with zipfile.ZipFile(empty, 'w'):
        pass
    invoke({'op': 'convert', 'paths': [str(empty)], 'dest': str(dst),
            'name': 'empty-out.7z', 'format': '7z', 'level': 5, 'volume': 0}, expect_error='empty')

    # Target encryption works and the source is still unencrypted.
    invoke({'op': 'convert', 'paths': [str(source)], 'dest': str(dst),
            'name': 'protected.7z', 'format': '7z', 'level': 5, 'threads': 2, 'volume': 0,
            'password': 'target-pass', 'hideNames': True})
    protected = dst / 'protected.7z'
    assert protected.is_file()
    invoke({'op': 'list', 'paths': [str(protected)]}, expect_error='password')
    assert hashlib.sha256(source.read_bytes()).hexdigest() == source_hash

    print('CONVERT ARCHIVE OK: 7z/zip/tar.gz, encrypted/volume/empty rejected, source intact')
