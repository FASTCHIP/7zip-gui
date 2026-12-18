import hashlib
import json
import os
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

exe = str(Path(sys.argv[1]).resolve())


with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    private_temp = root / 'temp'
    private_temp.mkdir()
    worker_env = dict(os.environ, TEMP=str(private_temp), TMP=str(private_temp),
                      TMPDIR=str(private_temp))

    def leftovers():
        found = [str(p.relative_to(root)) for p in root.rglob('.7zip-*')]
        found.extend('temp/' + p.name for p in private_temp.iterdir())
        return sorted(found)

    def invoke(req, expect_error=None, timeout=120):
        p = subprocess.run([exe], input=json.dumps(req, ensure_ascii=False) + '\n', text=True,
                           capture_output=True, encoding='utf-8', timeout=timeout, env=worker_env)
        assert p.stdout and p.returncode in (0, 1), (p.returncode, p.stderr, p.stdout[:400])
        result = json.loads(p.stdout.splitlines()[-1])
        assert not leftovers(), leftovers()
        if 'error' in result:
            if expect_error is not None:
                assert result['error'] in expect_error.split(), (result['error'], expect_error)
                return result
            raise ValueError(result['error'])
        assert expect_error is None, ('unexpected success', req)
        assert result.get('done') and p.returncode == 0, (p.returncode, result)
        return result

    def sha(path):
        return hashlib.sha256(Path(path).read_bytes()).hexdigest()

    def tree_hashes(paths):
        return {Path(p).name: sha(p) for p in paths}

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
    source_hash = sha(source)
    source_files = {
        'План.txt': (src_dir / 'План.txt').read_bytes(),
        'Документы/Отчёт.txt': (src_dir / 'Документы' / 'Отчёт.txt').read_bytes(),
        'Документы/Вложенная/данные.bin':
            (src_dir / 'Документы' / 'Вложенная' / 'данные.bin').read_bytes(),
    }

    dst = root / 'out'
    dst.mkdir()

    def extract_check(archive, tag, files, password=None):
        target = root / ('extract-' + tag)
        target.mkdir()
        req = {'op': 'extract', 'paths': [str(archive)], 'dest': str(target)}
        if password is not None:
            req['password'] = password
        invoke(req)
        for rel, data in files.items():
            assert (target / rel).read_bytes() == data, (tag, rel)

    def expect_tree(archive, tag, files=None, password=None):
        files = source_files if files is None else files
        items = invoke({'op': 'list', 'paths': [str(archive)]})['items']
        sizes = {i['path']: i['size'] for i in items if not i['folder']}
        for rel, data in files.items():
            assert sizes.get(rel) == len(data), (tag, rel, sizes)
        extract_check(archive, tag, files, password)

    res = invoke({'op': 'convert', 'paths': [str(source)], 'dest': str(dst),
                  'name': 'converted.7z', 'format': '7z', 'level': 5, 'threads': 2, 'volume': 0})
    out = dst / 'converted.7z'
    assert out.is_file() and out.stat().st_size > 100
    assert sha(source) == source_hash, 'source archive changed'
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

    # Existing destination is refused and nothing is overwritten.
    protected_hash = None
    invoke({'op': 'convert', 'paths': [str(source)], 'dest': str(dst),
            'name': 'converted.7z', 'format': '7z', 'level': 5, 'volume': 0}, expect_error='occupied')
    assert sha(source) == source_hash
    protected_hash = sha(out)

    # Destination split volumes remain refused regardless of source kind.
    invoke({'op': 'convert', 'paths': [str(source)], 'dest': str(dst),
            'name': 'split-out.7z', 'format': '7z', 'level': 5, 'volume': 1},
           expect_error='volume')
    assert not (dst / 'split-out.7z').exists() and not (dst / 'split-out.7z.001').exists()

    # Encrypted single-file source (7z with encrypted headers).
    secret_file = root / 'secret.txt'
    secret_file.write_text('secret payload', encoding='utf-8')
    secret_data = {'secret.txt': secret_file.read_bytes()}
    enc_dir = root / 'encrypted'
    enc_dir.mkdir()
    enc7z = enc_dir / 'enc.7z'
    invoke({'op': 'add', 'paths': [str(secret_file)], 'dest': str(enc_dir), 'name': enc7z.name,
            'format': '7z', 'level': 5, 'threads': 2, 'volume': 0,
            'password': 'pass-123', 'hideNames': True})
    enc7z_hash = sha(enc7z)
    for label, extra in [('missing', {}), ('wrong', {'sourcePassword': 'wrong-pass'}),
                         ('target-only', {'password': 'target-pass', 'hideNames': True})]:
        invoke({'op': 'convert', 'paths': [str(enc7z)], 'dest': str(dst),
                'name': 'from-enc-' + label + '.7z', 'format': '7z', 'level': 5,
                'threads': 2, 'volume': 0, **extra}, expect_error='password')
        assert not (dst / ('from-enc-' + label + '.7z')).exists(), label
        assert sha(enc7z) == enc7z_hash, label

    invoke({'op': 'convert', 'paths': [str(enc7z)], 'dest': str(dst),
            'name': 'from-enc.7z', 'format': '7z', 'level': 5, 'threads': 2, 'volume': 0,
            'sourcePassword': 'pass-123'})
    expect_tree(dst / 'from-enc.7z', 'from-enc', secret_data)
    assert sha(enc7z) == enc7z_hash

    # Source and destination passwords are independent.
    invoke({'op': 'convert', 'paths': [str(enc7z)], 'dest': str(dst),
            'name': 'from-enc-protected.zip', 'format': 'zip', 'level': 5, 'threads': 2,
            'volume': 0, 'sourcePassword': 'pass-123', 'password': 'target-pass'})
    protected_out = dst / 'from-enc-protected.zip'
    assert protected_out.is_file()
    invoke({'op': 'test', 'paths': [str(protected_out)], 'password': 'wrong-target'},
           expect_error='password backend')
    invoke({'op': 'test', 'paths': [str(protected_out)], 'password': 'pass-123'},
           expect_error='password backend')
    invoke({'op': 'test', 'paths': [str(protected_out)], 'password': 'target-pass'})
    extract_check(protected_out, 'protected', secret_data, password='target-pass')
    assert sha(enc7z) == enc7z_hash
    invoke({'op': 'list', 'paths': [str(enc7z)], 'password': 'pass-123'})
    invoke({'op': 'list', 'paths': [str(enc7z)], 'password': 'target-pass'},
           expect_error='password backend')

    # Encrypted ZIP entries (names visible, data encrypted).
    enc_zip = enc_dir / 'enc.zip'
    invoke({'op': 'add', 'paths': [str(secret_file)], 'dest': str(enc_dir), 'name': enc_zip.name,
            'format': 'zip', 'level': 5, 'threads': 2, 'volume': 0,
            'password': 'zip-pass-123'})
    enc_zip_hash = sha(enc_zip)
    for label, extra in [('missing', {}), ('wrong', {'sourcePassword': 'bad-zip-pass'})]:
        invoke({'op': 'convert', 'paths': [str(enc_zip)], 'dest': str(dst),
                'name': 'from-zip-enc-' + label + '.7z', 'format': '7z', 'level': 5,
                'threads': 2, 'volume': 0, **extra}, expect_error='password')
        assert not (dst / ('from-zip-enc-' + label + '.7z')).exists(), label
        assert sha(enc_zip) == enc_zip_hash, label
    invoke({'op': 'convert', 'paths': [str(enc_zip)], 'dest': str(dst),
            'name': 'from-zip-enc.7z', 'format': '7z', 'level': 5, 'threads': 2, 'volume': 0,
            'sourcePassword': 'zip-pass-123'})
    expect_tree(dst / 'from-zip-enc.7z', 'from-zip-enc', secret_data)
    assert sha(enc_zip) == enc_zip_hash

    # Encrypted 7z entries without header encryption.
    enc_entries = enc_dir / 'entries.7z'
    invoke({'op': 'add', 'paths': [str(secret_file)], 'dest': str(enc_dir),
            'name': enc_entries.name, 'format': '7z', 'level': 5, 'threads': 2,
            'volume': 0, 'password': 'entries-pass-123', 'hideNames': False})
    entries_hash = sha(enc_entries)
    invoke({'op': 'convert', 'paths': [str(enc_entries)], 'dest': str(dst),
            'name': 'from-entries-missing.zip', 'format': 'zip', 'level': 5,
            'threads': 2, 'volume': 0}, expect_error='password')
    invoke({'op': 'convert', 'paths': [str(enc_entries)], 'dest': str(dst),
            'name': 'from-entries-wrong.7z', 'format': '7z', 'level': 5,
            'threads': 2, 'volume': 0, 'sourcePassword': 'wrong'}, expect_error='password')
    invoke({'op': 'convert', 'paths': [str(enc_entries)], 'dest': str(dst),
            'name': 'from-entries.7z', 'format': '7z', 'level': 5, 'threads': 2,
            'volume': 0, 'sourcePassword': 'entries-pass-123'})
    expect_tree(dst / 'from-entries.7z', 'from-entries', secret_data)
    assert sha(enc_entries) == entries_hash

    # Multi-volume source sets: .7z.001 and .zip.001 stay single-volume in the output.
    big_file = root / 'big.bin'
    small_file = root / 'small.txt'
    big_file.write_bytes(os.urandom(1_300_000))
    small_file.write_text('multi-volume source\n', encoding='utf-8')
    multi_files = {'big.bin': big_file.read_bytes(), 'small.txt': small_file.read_bytes()}
    multi_inputs = [big_file, small_file]
    multi_dir = root / 'multi'
    multi_dir.mkdir()
    sets = {}
    for ext, flags in [('7z', {'threads': 1}), ('zip', {'threads': 1})]:
        name = 'multi.' + ext
        invoke({'op': 'add', 'paths': [str(p) for p in multi_inputs], 'dest': str(multi_dir),
                'name': name, 'format': ext, 'level': 0, 'threads': 2, 'volume': 1, **flags})
        first = multi_dir / (name + '.001')
        parts = sorted(multi_dir.glob(name + '.[0-9][0-9][0-9]'))
        assert first.is_file() and len(parts) >= 2, (ext, parts)
        sets[ext] = (first, parts, tree_hashes(parts))

    first7z, parts7z, hashes7z = sets['7z']
    invoke({'op': 'convert', 'paths': [str(first7z)], 'dest': str(dst),
            'name': 'from-multi7z.zip', 'format': 'zip', 'level': 1, 'threads': 2, 'volume': 0})
    expect_tree(dst / 'from-multi7z.zip', 'from-multi7z', multi_files)
    assert not list(dst.glob('from-multi7z*[0-9][0-9][0-9]'))
    assert tree_hashes(parts7z) == hashes7z

    firstzip, partszip, hashesszip = sets['zip']
    invoke({'op': 'convert', 'paths': [str(firstzip)], 'dest': str(dst),
            'name': 'from-multizip.7z', 'format': '7z', 'level': 1, 'threads': 2, 'volume': 0})
    expect_tree(dst / 'from-multizip.7z', 'from-multizip', multi_files)
    assert not list(dst.glob('from-multizip*[0-9][0-9][0-9]'))
    assert tree_hashes(partszip) == hashesszip

    # Encrypted multi-volume source with a separate source password.
    safe7z = multi_dir / 'safe.7z'
    invoke({'op': 'add', 'paths': [str(big_file)], 'dest': str(multi_dir),
            'name': safe7z.name, 'format': '7z', 'level': 0, 'threads': 2, 'volume': 1,
            'password': 'multi-pass-123', 'hideNames': True})
    safe_first = multi_dir / (safe7z.name + '.001')
    safe_parts = sorted(multi_dir.glob(safe7z.name + '.[0-9][0-9][0-9]'))
    assert len(safe_parts) >= 2, safe_parts
    safe_hashes = tree_hashes(safe_parts)
    for label, extra in [('missing', {}), ('wrong', {'sourcePassword': 'bad'})]:
        invoke({'op': 'convert', 'paths': [str(safe_first)], 'dest': str(dst),
                'name': 'from-safe-' + label + '.zip', 'format': 'zip', 'level': 5,
                'threads': 2, 'volume': 0, **extra}, expect_error='password')
        assert not (dst / ('from-safe-' + label + '.zip')).exists(), label
        assert tree_hashes(safe_parts) == safe_hashes, label
    invoke({'op': 'convert', 'paths': [str(safe_first)], 'dest': str(dst),
            'name': 'from-safe.zip', 'format': 'zip', 'level': 5, 'threads': 2,
            'volume': 0, 'sourcePassword': 'multi-pass-123'})
    expect_tree(dst / 'from-safe.zip', 'from-safe', {'big.bin': big_file.read_bytes()})
    assert tree_hashes(safe_parts) == safe_hashes

    # Missing numbered part is rejected through the set scanner.
    broken_dir = root / 'broken'
    broken_dir.mkdir()
    (broken_dir / 'broken.7z.001').write_bytes(first7z.read_bytes())
    (broken_dir / 'broken.7z.003').write_bytes(parts7z[1].read_bytes())
    invoke({'op': 'convert', 'paths': [str(broken_dir / 'broken.7z.001')], 'dest': str(dst),
            'name': 'from-broken.7z', 'format': '7z', 'level': 5, 'volume': 0},
           expect_error='sequence')
    assert not (dst / 'from-broken.7z').exists()

    # Generic .001 split of a ZIP body (not .zip.001) goes through the joined path.
    split_dir = root / 'generic'
    split_dir.mkdir()
    raw = source.read_bytes()
    cut = len(raw) // 2
    generic1 = split_dir / 'generic.bin.001'
    generic2 = split_dir / 'generic.bin.002'
    generic1.write_bytes(raw[:cut])
    generic2.write_bytes(raw[cut:])
    generic_hashes = tree_hashes([generic1, generic2])
    invoke({'op': 'convert', 'paths': [str(generic1)], 'dest': str(dst),
            'name': 'from-generic.7z', 'format': '7z', 'level': 5, 'threads': 2, 'volume': 0})
    expect_tree(dst / 'from-generic.7z', 'from-generic')
    assert tree_hashes([generic1, generic2]) == generic_hashes

    # Empty archive: refused rather than creating a meaningless output.
    empty = root / 'empty.zip'
    with zipfile.ZipFile(empty, 'w'):
        pass
    invoke({'op': 'convert', 'paths': [str(empty)], 'dest': str(dst),
            'name': 'empty-out.7z', 'format': '7z', 'level': 5, 'volume': 0}, expect_error='empty')
    assert not (dst / 'empty-out.7z').exists()

    # Target encryption on a plain source still works and leaves the source intact.
    invoke({'op': 'convert', 'paths': [str(source)], 'dest': str(dst),
            'name': 'protected.7z', 'format': '7z', 'level': 5, 'threads': 2, 'volume': 0,
            'password': 'target-pass', 'hideNames': True})
    protected = dst / 'protected.7z'
    assert protected.is_file()
    invoke({'op': 'list', 'paths': [str(protected)]}, expect_error='password')
    assert sha(source) == source_hash
    assert sha(out) == protected_hash

    print('CONVERT ARCHIVE OK: 7z/zip/tar.gz, encrypted 7z/ZIP sources, multi-volume and .001 sources, '
          'split destination/empty rejected, sources intact, no leftovers')
