"""RC9 lane D: nested 7z/ZIP chains are edited bottom-up and the outer commits once.

Run with: python3 tests/nested_update.py /abs/path/to/worker
Synthetic files only; the outer archive is verified independently of worker codes.
"""
import base64, hashlib, json, os, secrets, shutil, subprocess as sp, sys, tempfile, zipfile
from pathlib import Path

worker = Path(sys.argv[1]).resolve()
cli = worker.with_name('7zz')
LAST_STDERR = ''


def data(raw):
    return base64.b64encode(raw).decode()


def call(archive, chain, expect=None, ack=True, hook=None, **args):
    """One update request. Verifies the barrier count: exactly one ready per success."""
    global LAST_STDERR
    request = dict(op='update', paths=[str(archive)], chain=list(chain), **args)
    p = sp.Popen([worker], stdin=sp.PIPE, stdout=sp.PIPE, stderr=sp.PIPE, text=True)
    stdin, stdout = p.stdin, p.stdout
    assert stdin is not None and stdout is not None, 'no pipes'
    def send(obj):
        stdin.write(json.dumps(obj) + '\n')
        stdin.flush()
    staged, event = [], {}
    try:
        send(request)
        for line in stdout:
            event = json.loads(line)
            if 'progress' in event:
                continue
            if event.get('ready'):
                staged.append(event)
                if hook:
                    hook(len(staged))
                send({'commit': ack})
                continue
            break
    finally:
        try:
            stdin.close()
        except OSError:
            pass
        rc = p.wait(timeout=120)
        LAST_STDERR = p.stderr.read() if p.stderr is not None else ''
        p.stderr = None
    assert len(staged) <= 1, ('more than one commit barrier', staged)
    if expect:
        assert rc == 1 and event.get('error') in expect.split(), (expect, rc, event.get('error'), chain)
    else:
        assert rc == 0 and event.get('done') and len(staged) == 1, (rc, event.get('error'), len(staged), chain)
    return event


def info(archive, chain=(), **extra):
    request = dict(op='list', paths=[str(archive)])
    if chain:
        request['chain'] = list(chain)
    request.update(extra)
    p = sp.run([worker], input=json.dumps(request) + '\n', capture_output=True, text=True, timeout=120)
    lines = [line for line in p.stdout.splitlines() if line.strip()]
    event = json.loads(lines[-1])
    assert p.returncode == 0 and event.get('done'), (event, p.stderr)
    return event


def read_member(archive, name, tmp):
    if Path(archive).suffix.lower() == '.zip':
        with zipfile.ZipFile(archive) as z:
            return z.read(name)
    out = Path(tempfile.mkdtemp(dir=tmp))
    sp.run([cli, 'x', '-bso0', '-spd', '-y', '--', str(archive), name], cwd=out, check=True)
    return (out / name).read_bytes()


def unwrap(archive, chain, tmp):
    """Materialize every layer independently of the worker."""
    files, current = [Path(archive)], Path(archive)
    for index, name in enumerate(chain):
        nxt = Path(tmp) / ('level{}{}'.format(index, Path(name).suffix))
        nxt.write_bytes(read_member(current, name, tmp))
        files.append(nxt)
        current = nxt
    return files


def names(archive):
    archive = Path(archive)
    if archive.suffix.lower() == '.zip':
        with zipfile.ZipFile(archive) as z:
            return z.namelist()
    text = sp.run([cli, 'l', '-slt', '-ba', '--', str(archive)],
                  capture_output=True, text=True, check=True).stdout
    found = [line[7:] for line in text.splitlines() if line.startswith('Path = ')]
    return [name for name in found if name not in (archive.name, str(archive))]


def intact(archive):
    sp.run([cli, 't', '-bso0', '-spd', '--', str(archive)], check=True)


def two_level(root):
    stage = root / 'stage2'
    (stage / 'sub').mkdir(parents=True)
    with zipfile.ZipFile(stage / 'sub' / 'inner.zip', 'w', zipfile.ZIP_DEFLATED) as z:
        z.writestr('data/report.txt', b'inner-old')
        z.writestr('data/keep.bin', b'K' * 257)
        z.writestr('notes.txt', b'note')
        z.writestr('empty/', b'')
    (stage / 'sub' / 'other.txt').write_bytes(b'other')
    sp.run([cli, 'a', '-bso0', '-spd', '--', 'mid.7z', 'sub'], cwd=stage, check=True)
    with zipfile.ZipFile(root / 'outer.zip', 'w', zipfile.ZIP_DEFLATED) as z:
        z.writestr('archives/mid.7z', (stage / 'mid.7z').read_bytes())
        z.writestr('top.txt', b'top')
        z.writestr('adir.zip/', b'')
        z.writestr('notes.txt', b'plain')
        z.writestr('fake.zip', b'not an archive')
    os.chmod(root / 'outer.zip', 0o640)
    return ['archives/mid.7z', 'sub/inner.zip']


def three_level(root):
    stage = root / 'stage3'
    (stage / 'deep').mkdir(parents=True)
    (stage / 'layers').mkdir()
    with zipfile.ZipFile(stage / 'deep' / 'l3.zip', 'w', zipfile.ZIP_DEFLATED) as z:
        z.writestr('doc.txt', b'doc-old')
        z.writestr('dir/x.bin', b'\x00\x01' * 100)
    sp.run([cli, 'a', '-bso0', '-spd', '--', 'l2.7z', 'deep'], cwd=stage, check=True)
    with zipfile.ZipFile(stage / 'layers' / 'l1.zip', 'w', zipfile.ZIP_STORED) as z:
        z.writestr('l2.7z', (stage / 'l2.7z').read_bytes())
        z.writestr('lid.txt', b'lid')
    (stage / 'root.txt').write_bytes(b'root')
    sp.run([cli, 'a', '-bso0', '-spd', '--', 'outer3.7z', 'layers', 'root.txt'], cwd=stage, check=True)
    shutil.move(str(stage / 'outer3.7z'), str(root / 'outer3.7z'))
    os.chmod(root / 'outer3.7z', 0o640)
    return ['layers/l1.zip', 'l2.7z', 'deep/l3.zip']


def extras(root):
    """Containers holding an encrypted and a symlinked member archive."""
    stage = root / 'stagex'
    stage.mkdir()
    (stage / 'secret').write_bytes(b'secret')
    sp.run([cli, 'a', '-bso0', '-spd', '-tzip', '-p', '--', 'enc.zip', 'secret'],
           input=os.urandom(16).hex().encode()+b'\n', cwd=stage, check=True)
    (stage / 'target.txt').write_bytes(b'target')
    os.symlink('target.txt', stage / 'link.txt')
    sp.run([cli, 'a', '-bso0', '-spd', '-tzip', '-snl', '--', 'link.zip', 'link.txt'],
           cwd=stage, check=True)
    with zipfile.ZipFile(root / 'extras.zip', 'w', zipfile.ZIP_STORED) as z:
        z.writestr('enc.zip', (stage / 'enc.zip').read_bytes())
        z.writestr('link.zip', (stage / 'link.zip').read_bytes())
    return root / 'extras.zip'


def leftovers(root):
    return sorted(p.name for p in Path(root).glob('.7zip-*'))


with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    os.chdir(root)
    chain2 = two_level(root)
    outer = root / 'outer.zip'
    pristine2 = outer.read_bytes()
    work = root / 'work'
    work.mkdir()

    # --- 1. Two levels: edit innermost, rewrap 7z in ZIP, commit outer once. ---
    rev, before = info(outer, chain2)['revision'], outer.read_bytes()

    def barrier(n):
        assert n == 1, n
        assert outer.read_bytes() == before, 'outer replaced before the commit barrier'

    result = call(outer, chain2, revision=rev, action='edit', members=['data/report.txt'],
                  body=data(b'inner-new'), hook=barrier)
    assert result['revision'] == info(outer)['revision'] != rev
    assert outer.stat().st_mode & 0o777 == 0o640
    assert not leftovers(root)

    files = unwrap(outer, chain2, work)
    mid, inner = files[-2], files[-1]
    with zipfile.ZipFile(inner) as z:
        assert z.testzip() is None
        assert z.read('data/report.txt') == b'inner-new'
        assert z.read('data/keep.bin') == b'K' * 257
        assert z.read('notes.txt') == b'note'
        assert 'empty/' in z.namelist()
    assert set(names(mid)) == {'sub', 'sub/inner.zip', 'sub/other.txt'}, names(mid)
    assert read_member(mid, 'sub/other.txt', work) == b'other'
    with zipfile.ZipFile(outer) as z:
        assert z.testzip() is None and z.read('top.txt') == b'top'
    assert result['items'] and result['summary']['files'] == 3
    listed = info(outer, chain2)['summary']
    assert (listed['files'], listed['size'], listed['folders']) == \
           (result['summary']['files'], result['summary']['size'], result['summary']['folders'])
    print('NESTED OK: two levels, innermost edit, middle archive intact, single barrier')

    # --- 2. Consecutive nested actions reuse the new outer revision. ---
    rev = result['revision']
    result = call(outer, chain2, revision=rev, action='delete', members=['notes.txt'])
    files = unwrap(outer, chain2, work)
    assert 'notes.txt' not in names(files[-1]) and names(files[-1]).count('empty/') == 1
    assert read_member(files[-2], 'sub/other.txt', work) == b'other'
    rev = result['revision']
    result = call(outer, chain2, revision=rev, action='mkdir', name='made')
    rev = result['revision']
    result = call(outer, chain2, revision=rev, action='create', prefix='made/', name='blank')
    rev = result['revision']
    plus = root / 'plus.txt'
    plus.write_bytes(b'added')
    result = call(outer, chain2, revision=rev, action='add', prefix='made/', sources=[str(plus)])
    rev = result['revision']
    result = call(outer, chain2, revision=rev, action='rename', members=['data/keep.bin'],
                  name='keep2.bin')
    files = unwrap(outer, chain2, work)
    with zipfile.ZipFile(files[-1]) as z:
        assert z.testzip() is None
        assert z.read('data/report.txt') == b'inner-new'
        assert z.read('data/keep2.bin') == b'K' * 257
        assert z.read('made/blank') == b'' and z.read('made/plus.txt') == b'added'
        assert 'notes.txt' not in z.namelist()
    assert read_member(files[-2], 'sub/other.txt', work) == b'other'
    assert plus.read_bytes() == b'added'
    assert not leftovers(root)
    print('NESTED OK: delete, mkdir, create, add, rename inside the innermost archive')

    # --- 1b. One level: the outer ZIP holds the edited ZIP directly. ---
    one = root / 'inner1.zip'
    with zipfile.ZipFile(one, 'w', zipfile.ZIP_DEFLATED) as z:
        z.writestr('a.txt', b'one')
    outer1 = root / 'outer1.zip'
    with zipfile.ZipFile(outer1, 'w', zipfile.ZIP_STORED) as z:
        z.writestr('inner1.zip', one.read_bytes())
    call(outer1, ['inner1.zip'], revision=info(outer1)['revision'],
         action='edit', members=['a.txt'], body=data(b'two'))
    with zipfile.ZipFile(outer1) as z:
        assert z.testzip() is None and z.namelist() == ['inner1.zip']
        check = root / 'inner1-check.zip'
        check.write_bytes(z.read('inner1.zip'))
    with zipfile.ZipFile(check) as z:
        assert z.testzip() is None and z.read('a.txt') == b'two'
    assert not leftovers(root)
    print('NESTED OK: single-level chain rewraps once and keeps the member list')

    # --- 3. Three levels: ZIP -> 7z -> ZIP, rename in the deepest archive. ---
    outer3 = root / 'outer3.7z'
    chain3 = three_level(root)
    rev3 = info(outer3)['revision']
    res3 = call(outer3, chain3, revision=rev3, action='rename',
                members=['doc.txt'], name='renamed.txt')
    deep = unwrap(outer3, chain3, work)
    assert set(names(deep[0])) == {'layers', 'layers/l1.zip', 'root.txt'}, names(deep[0])
    assert set(names(deep[1])) == {'l2.7z', 'lid.txt'}
    assert read_member(deep[1], 'lid.txt', work) == b'lid'
    assert set(names(deep[2])) == {'deep', 'deep/l3.zip'}, names(deep[2])
    assert set(names(deep[3])) == {'renamed.txt', 'dir/x.bin'}
    assert read_member(deep[3], 'dir/x.bin', work) == b'\x00\x01' * 100
    assert read_member(outer3, 'root.txt', work) == b'root'
    intact(outer3)
    res3 = call(outer3, chain3, revision=res3['revision'], action='create', name='brand')
    deep = unwrap(outer3, chain3, work)
    assert 'brand' in names(deep[3]) and 'renamed.txt' in names(deep[3])
    assert set(names(deep[2])) == {'deep', 'deep/l3.zip'}, names(deep[2])
    assert read_member(deep[1], 'lid.txt', work) == b'lid'
    stale3 = outer3.read_bytes()
    call(outer3, chain3, expect='changed', revision=rev3, action='create', name='late')
    assert outer3.read_bytes() == stale3 and not leftovers(root)
    print('NESTED OK: three levels, independent unwrap, stale original revision refused')

    # --- 4. Rejections must leave the outer byte-identical. ---
    os.chmod(outer, 0o640)

    def rejected(label, chain, expect, **args):
        outer.write_bytes(pristine2)
        os.chmod(outer, 0o640)
        args.setdefault('revision', info(outer)['revision'])
        before = outer.read_bytes()
        call(outer, chain, expect=expect, **args)
        assert outer.read_bytes() == before, label
        assert not leftovers(root), (label, leftovers(root))
        print('READ-ONLY OK:', label)

    rejected('stale outer revision', chain2, 'changed', revision='1:1:1:1:1',
             action='edit', members=['data/report.txt'], body=data(b'x'))
    rejected('missing chain member', ['archives/none.7z', 'sub/inner.zip'], 'changed',
             action='edit', members=['data/report.txt'], body=data(b'x'))
    rejected('folder chain member', ['adir.zip'], 'changed readonly',
             action='edit', members=['data/report.txt'], body=data(b'x'))
    rejected('unsupported chain type', ['notes.txt'], 'readonly',
             action='edit', members=['data/report.txt'], body=data(b'x'))
    rejected('damaged chain archive', ['fake.zip'], 'backend readonly',
             action='edit', members=['data/report.txt'], body=data(b'x'))
    rejected('chain deeper than three', ['a.zip', 'b.zip', 'c.zip', 'd.zip'], 'limit',
             action='edit', members=['data/report.txt'], body=data(b'x'))
    rejected('unsafe chain path', ['../evil.zip'], 'path',
             action='edit', members=['data/report.txt'], body=data(b'x'))
    rejected('oversized cumulative work', chain2, 'limit',
             action='edit', members=['data/report.txt'], body=data(b'x'), limit=1)
    rejected('user internal flag', chain2, 'readonly format', internal=True,
             action='edit', members=['data/report.txt'], body=data(b'x'))
    rejected('user child flag', chain2, 'readonly format', child=True,
             action='edit', members=['data/report.txt'], body=data(b'x'))
    rejected('adding original into itself',chain2,'special',action='add',sources=[str(outer)])
    rejected('adding parent directory into itself',chain2,'special',action='add',sources=[str(root)])
    rejected('user replace-child', chain2, 'readonly format', action='replace-child',
             members=['archives/mid.7z'], replacement=str(outer))
    rejected('missing innermost member', chain2, 'changed',
             action='edit', members=['absent'], body=data(b'x'))
    rejected('innermost collision', chain2, 'occupied', action='create', name='notes.txt')
    rejected('cancel at barrier', chain2, 'cancel', ack=False,
             action='edit', members=['data/report.txt'], body=data(b'x'))

    # Multi-volume outer stays read-only even though the tail name looks editable.
    vol = root / 'vol.zip'
    vol.write_bytes(pristine2)
    (root / 'vol.z01').write_bytes(b'volume')
    call(vol, chain2, expect='readonly', revision=info(vol)['revision'],
         action='edit', members=['data/report.txt'], body=data(b'x'))
    assert (root / 'vol.z01').read_bytes() == b'volume'
    (root / 'vol.z01').unlink()
    vol.unlink()
    print('READ-ONLY OK: multivolume outer')

    # Symlinked outer and unsupported outer type.
    link = root / 'outer-link.zip'
    link.symlink_to(outer)
    call(link, chain2, expect='path readonly changed', revision=info(outer)['revision'],
         action='edit', members=['data/report.txt'], body=data(b'x'))
    link.unlink()
    assert outer.read_bytes() == pristine2
    tar = root / 'outer.tar'
    tar.write_bytes(pristine2)
    call(tar, chain2, expect='readonly', revision=info(tar)['revision'],
         action='edit', members=['data/report.txt'], body=data(b'x'))
    assert tar.read_bytes() == pristine2
    print('READ-ONLY OK: symlink and non-7z/ZIP outer')

    # Encrypted and symlinked chain members.
    extra = extras(root)
    extra_before = extra.read_bytes()
    rev = info(extra)['revision']
    call(extra, ['enc.zip'], expect='password readonly', revision=rev,
         action='edit', members=['secret'], body=data(b'x'))
    call(extra, ['link.zip'], expect='special readonly path', revision=rev,
         action='edit', members=['x'], body=data(b'x'))
    assert extra.read_bytes() == extra_before
    print('READ-ONLY OK: encrypted and symlinked chain members')

    # --- 5. The real outer must not be replaced while the edit is racing. ---
    outer.write_bytes(pristine2)
    os.chmod(outer, 0o640)
    rev = info(outer)['revision']

    def race(n):
        outer.write_bytes(b'replaced-during-edit')

    call(outer, chain2, expect='changed', revision=rev, action='edit',
         members=['data/report.txt'], body=data(b'x'), hook=race)
    assert outer.read_bytes() == b'replaced-during-edit'
    outer.write_bytes(pristine2)
    assert not leftovers(root)
    print('NESTED OK: concurrent outer change refused, no private leftovers')

    # --- 6. Encrypted layers: one password, bottom-up rewrap, levels preserved. ---
    secret = 'pw-' + secrets.token_hex(10)

    def zip_secure(path):
        """Every file member of the ZIP must carry the encrypted flag."""
        with zipfile.ZipFile(path) as z:
            files = [i for i in z.infolist() if not i.is_dir()]
            return bool(files) and all(i.flag_bits & 1 for i in files)

    def member_pw(archive, name, key):
        """Extract one member through the engine: the key travels on stdin only."""
        p = sp.run([cli, 'x', '-so', '-ssc', '-spd', '--', str(archive), name],
                   input=(key + '\n').encode(), capture_output=True, timeout=120)
        assert p.returncode == 0, (archive, name, p.returncode, p.stdout[:200])
        return p.stdout

    def locked(archive):
        """A 7z with encrypted headers must refuse a listing without the key."""
        p = sp.run([cli, 'l', '-bso0', '-spd', '--', str(archive)],
                   input=b'\n', capture_output=True, timeout=120)
        return p.returncode != 0

    def encrypted_chain(tag, secure_outer, secure_mid, secure_inner, keys=None):
        outer_key, mid_key, inner_key = keys if keys is not None else (secret,) * 3
        stage = root / ('enc-' + tag)
        stage.mkdir()
        (stage / 'report.txt').write_bytes(b'secure-old')
        (stage / 'keep.bin').write_bytes(b'K' * 513)
        (stage / 'other.txt').write_bytes(b'other')
        inner_args = [cli, '-bso0', '-bsp0', 'a', '-tzip', '--', 'inner.zip', 'report.txt', 'keep.bin']
        if secure_inner:
            inner_args[5:5] = ['-p', '-mem=AES256']
        sp.run(inner_args, cwd=stage, check=True, timeout=120,
               input=(inner_key + '\n').encode() if secure_inner else b'')
        mid_args = [cli, '-bso0', '-bsp0', 'a', '-t7z', '--', 'mid.7z', 'inner.zip', 'other.txt']
        if secure_mid:
            mid_args[5:5] = ['-p', '-mhe=on']
        sp.run(mid_args, cwd=stage, check=True, timeout=120,
               input=(mid_key + '\n').encode() if secure_mid else b'')
        outer_dir = root / ('out-' + tag)
        outer_dir.mkdir()
        outer = outer_dir / 'outer.zip'
        if secure_outer:
            shutil.copy(str(stage / 'mid.7z'), str(outer_dir / 'mid.7z'))
            (outer_dir / 'top.txt').write_bytes(b'top')
            sp.run([cli, '-bso0', '-bsp0', 'a', '-tzip', '-p', '-mem=AES256', '--',
                    'outer.zip', 'mid.7z', 'top.txt'], cwd=outer_dir, check=True, timeout=120,
                   input=(outer_key + '\n').encode())
        else:
            with zipfile.ZipFile(outer, 'w', zipfile.ZIP_STORED) as z:
                z.writestr('mid.7z', (stage / 'mid.7z').read_bytes())
                z.writestr('top.txt', b'top')
        os.chmod(outer, 0o640)
        return outer, ['mid.7z', 'inner.zip'], stage

    # 6a. Plain outer, encrypted 7z middle, encrypted ZIP innermost.
    outer, chain, stage = encrypted_chain('mixed', False, True, True)
    assert locked(stage / 'mid.7z') and zip_secure(stage / 'inner.zip')
    rev = info(outer, chain, password=secret)['revision']
    pristine = outer.read_bytes()

    def barrier(n):
        assert n == 1, n
        assert outer.read_bytes() == pristine, 'outer replaced before the barrier'

    result = call(outer, chain, revision=rev, action='edit', members=['report.txt'],
                  body=data(b'secure-new'), password=secret, protected=True, hook=barrier)
    assert result['revision'] != rev and not leftovers(outer.parent) and not leftovers(root)
    assert secret not in LAST_STDERR, LAST_STDERR[:400]
    assert outer.stat().st_mode & 0o777 == 0o640
    with zipfile.ZipFile(outer) as z:  # the plain outer still opens without a key
        assert z.testzip() is None and z.read('top.txt') == b'top'
        mid = root / 'edit-mid.7z'
        mid.write_bytes(z.read('mid.7z'))
    assert locked(mid), 'middle 7z lost header encryption'
    inner = root / 'edit-inner.zip'
    inner.write_bytes(member_pw(mid, 'inner.zip', secret))
    assert zip_secure(inner), 'innermost ZIP lost encryption'
    assert member_pw(inner, 'report.txt', secret) == b'secure-new'
    assert member_pw(inner, 'keep.bin', secret) == b'K' * 513
    assert member_pw(mid, 'other.txt', secret) == b'other'
    edited_outer = outer.read_bytes()
    assert edited_outer != pristine
    print('NESTED SECURE OK: plain outer, encrypted 7z and ZIP layers, single barrier')

    # 6b. The same chain without the key, with a wrong key and with a stale revision.
    rev = result['revision']
    for label, extra in (('missing key', {}), ('wrong key', {'password': 'bad-' + secrets.token_hex(8)})):
        args = dict(action='edit', members=['report.txt'], body=data(b'x'))
        args.update(extra)
        if extra:
            args['protected'] = True
        before = outer.read_bytes()
        call(outer, chain, expect='password backend', revision=rev, **args)
        assert outer.read_bytes() == before, label
        assert info(outer, chain, password=secret)['revision'] == rev, label
        assert not leftovers(outer.parent) and not leftovers(root), (label, leftovers(outer.parent))
        print('NESTED READ-ONLY OK:', label)
    call(outer, chain, expect='changed', revision='1:1:1:1:1', action='edit',
         members=['report.txt'], body=data(b'x'), password=secret, protected=True)
    assert outer.read_bytes() == edited_outer
    assert not leftovers(outer.parent) and not leftovers(root)
    print('NESTED READ-ONLY OK: stale outer revision with a key')

    # 6c. A password offered for a chain that has no encrypted layer is refused.
    plain = root / 'outer.zip'
    assert plain.read_bytes() == pristine2
    call(plain, chain2, expect='readonly', revision=info(plain)['revision'], action='edit',
         members=['data/report.txt'], body=data(b'x'), password=secret, protected=True)
    call(plain, chain2, expect='password', revision=info(plain)['revision'], action='edit',
         members=['data/report.txt'], body=data(b'x'), password='line' + chr(10) + 'break', protected=True)
    assert plain.read_bytes() == pristine2
    assert not leftovers(root)
    print('NESTED READ-ONLY OK: password without encrypted layers, invalid password bytes')

    # 6d. Fully encrypted chain: the key rewraps every level and nothing leaks.
    outer, chain, stage = encrypted_chain('all', True, True, True)
    assert zip_secure(outer) and locked(stage / 'mid.7z') and zip_secure(stage / 'inner.zip')
    rev = info(outer, chain, password=secret)['revision']
    pristine = outer.read_bytes()
    result = call(outer, chain, revision=rev, action='rename', members=['report.txt'],
                  name='renamed.txt', password=secret, protected=True)
    renamed_outer = outer.read_bytes()
    assert secret not in LAST_STDERR, LAST_STDERR[:400]
    assert zip_secure(outer), 'outer ZIP lost encryption'
    mid = root / 'all-mid.7z'
    mid.write_bytes(member_pw(outer, 'mid.7z', secret))
    assert locked(mid), 'middle 7z lost header encryption'
    inner = root / 'all-inner.zip'
    inner.write_bytes(member_pw(mid, 'inner.zip', secret))
    assert zip_secure(inner), 'innermost ZIP lost encryption'
    assert member_pw(inner, 'renamed.txt', secret) == b'secure-old'
    assert member_pw(inner, 'keep.bin', secret) == b'K' * 513
    assert member_pw(mid, 'other.txt', secret) == b'other'
    assert member_pw(outer, 'top.txt', secret) == b'top'
    rev = result['revision']
    call(outer, chain, expect='password backend', revision=rev, action='edit',
         members=['renamed.txt'], body=data(b'x'), password='bad-' + secrets.token_hex(8), protected=True)
    call(outer, chain, expect='password', revision=rev, action='create', name='late')
    assert renamed_outer != pristine and outer.read_bytes() == renamed_outer
    assert not leftovers(outer.parent) and not leftovers(root)
    assert member_pw(inner, 'renamed.txt', secret) == b'secure-old'
    print('NESTED SECURE OK: fully encrypted chain, every level still protects its data')

    # 6e. Validate independent keys and a plaintext middle before testing a failed edit.
    def distinct_fixture(tag, protect_middle):
        keys = (secrets.token_hex(16), secrets.token_hex(16) if protect_middle else '', secrets.token_hex(16))
        outer, chain, stage = encrypted_chain(tag, True, protect_middle, True, keys)
        digest = hashlib.sha256(outer.read_bytes()).digest()
        assert zip_secure(outer) and locked(stage / 'mid.7z') == protect_middle
        assert member_pw(outer, 'mid.7z', keys[0]) == (stage / 'mid.7z').read_bytes()
        inner = stage / 'inner.zip'
        assert zip_secure(inner) and member_pw(stage / 'mid.7z', 'inner.zip', keys[1]) == inner.read_bytes()
        assert member_pw(inner, 'report.txt', keys[2]) == b'secure-old'
        assert member_pw(inner, 'keep.bin', keys[2]) == b'K' * 513
        assert hashlib.sha256(outer.read_bytes()).digest() == digest
        return outer, chain, keys, digest

    for protected_mid in (True, False):
        outer, chain, keys, before = distinct_fixture('distinct-' + str(protected_mid), protected_mid)
        rev = info(outer, password=keys[0])['revision']
        call(outer, chain, revision=rev, action='edit', members=['report.txt'], body=data(b'not-committed'),
             password=keys[0], protected=True, expect='password backend readonly', ack=False)
        assert hashlib.sha256(outer.read_bytes()).digest() == before
        assert not leftovers(outer.parent) and not leftovers(root)
        print('NESTED SECURE OK: outer key alone refused; protected middle:', protected_mid)

        # The same chain edited with one key per level: the inner layer only opens
        # with its own key, and every layer must keep the encryption it had.
        def barrier(n):
            assert n == 1, n
            assert hashlib.sha256(outer.read_bytes()).digest() == before, 'outer replaced before the barrier'

        rev_before = info(outer, password=keys[0])['revision']
        result = call(outer, chain, revision=rev_before, action='edit',
                      members=['report.txt'], body=data(b'split-new'), passwords=list(keys), hook=barrier)
        assert result['revision'] != rev_before
        assert outer.stat().st_mode & 0o777 == 0o640
        assert not leftovers(outer.parent) and not leftovers(root)
        assert zip_secure(outer), 'outer ZIP lost encryption'
        mid = root / ('split-mid-{}.7z'.format(protected_mid))
        mid.write_bytes(member_pw(outer, 'mid.7z', keys[0]))
        assert locked(mid) == protected_mid, 'middle layer changed its encryption'
        inner = root / ('split-inner-{}.zip'.format(protected_mid))
        inner.write_bytes(member_pw(mid, 'inner.zip', keys[1]))
        assert zip_secure(inner), 'innermost ZIP lost encryption'
        assert member_pw(inner, 'report.txt', keys[2]) == b'split-new'
        assert member_pw(inner, 'keep.bin', keys[2]) == b'K' * 513
        assert member_pw(mid, 'other.txt', keys[1]) == b'other'
        edited = hashlib.sha256(outer.read_bytes()).digest()
        assert edited != before
        # A wrong key on the innermost level is refused and the outer stays intact.
        bad = list(keys)
        bad[2] = 'bad-' + secrets.token_hex(8)
        call(outer, chain, expect='password', revision=result['revision'], action='edit',
             members=['report.txt'], body=data(b'x'), passwords=bad)
        assert hashlib.sha256(outer.read_bytes()).digest() == edited
        assert not leftovers(outer.parent) and not leftovers(root)
        print('NESTED SECURE OK: per-level keys edit, wrong inner key refused; protected middle:', protected_mid)

print('NESTED ALL OK: recursive bottom-up edits, safety barriers, read-only cases')