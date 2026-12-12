"""Ordinary TAR, TAR.GZ and TAR.XZ changes must be verified independently."""
import base64, gzip, io, json, lzma, os, subprocess as sp, sys, tarfile, tempfile
from pathlib import Path

exe = Path(sys.argv[1]).resolve()
cli = exe.with_name('7zz')


def call(archive, op='list', ack=True, hook=None, err=None, **args):
    p = sp.Popen([exe], stdin=sp.PIPE, stdout=sp.PIPE, text=True)
    stdin, stdout = p.stdin, p.stdout
    if stdin is None or stdout is None:
        raise RuntimeError('No pipes')

    def send(obj):
        stdin.write(json.dumps(obj) + '\n')
        stdin.flush()

    send(dict(op=op, paths=[str(archive)], **args))
    staged = False
    event = {}
    for line in stdout:
        event = json.loads(line)
        if 'progress' in event:
            continue
        if event.get('ready'):
            staged = True
            if hook:
                hook()
            send({'commit': ack})
            continue
        break
    stdin.close()
    rc = p.wait(timeout=30)
    if err:
        assert rc == 1 and event.get('error') in err.split(), (err, event, args)
    else:
        assert rc == 0 and event.get('done') and (op != 'update' or staged), (event, args)
    return event


def data(b):
    return base64.b64encode(b).decode()


def rev_of(path):
    """Same revision string the worker builds, without opening the archive."""
    st = os.lstat(path)
    return f'{st.st_dev}:{st.st_ino}:{st.st_size}:{st.st_ctime_ns // 10**9}:{st.st_ctime_ns % 10**9}'


def members(path):
    with tarfile.open(path) as t:
        return {m.name: m for m in t.getmembers()}


def read(path, name):
    with tarfile.open(path) as t:
        f = t.extractfile(name)
        assert f is not None, name
        return f.read()


def independent(path):
    """Decompress with the standard library and read every member."""
    raw = Path(path).read_bytes()
    if str(path).endswith('.gz'):
        raw = gzip.decompress(raw)
    elif str(path).endswith('.xz'):
        raw = lzma.decompress(raw)
    with tarfile.open(fileobj=io.BytesIO(raw)) as t:
        for m in t.getmembers():
            if m.isfile():
                f = t.extractfile(m)
                assert f is not None and len(f.read()) == m.size
            assert m.name and not m.name.startswith('../')


def entry(t, name, payload=None, mode=0o640, mtime=1600000000,
          typ=tarfile.REGTYPE, link=''):
    ti = tarfile.TarInfo(name)
    ti.type, ti.mode, ti.mtime = typ, mode, mtime
    ti.linkname = link
    if payload is not None:
        ti.size = len(payload)
        t.addfile(ti, io.BytesIO(payload))
    else:
        t.addfile(ti)


def build(path, fmt, names, longdeep=False):
    member, sent, deep = names
    with tarfile.open(path, 'w', format=fmt) as t:
        entry(t, member, b'old!')
        entry(t, sent, b'keep')
        entry(t, deep, b'nested')
        entry(t, 'in/empty', typ=tarfile.DIRTYPE, mode=0o750)
        entry(t, 'empty2/child', typ=tarfile.DIRTYPE, mode=0o700)
        if longdeep:
            entry(t, 'd/' + 'y' * 110 + '/leaf.bin', b'long')
    return names


def raw_tar(flag, name='special', payload=b''):
    h = bytearray(512)
    h[0:len(name)] = name.encode()
    h[100:108] = b'0000644\0'
    h[108:116] = b'0000000\0'
    h[116:124] = b'0000000\0'
    h[124:136] = ('%011o\0' % len(payload)).encode()
    h[136:148] = b'00000000000\0'
    h[156] = ord(flag)
    h[257:263] = b'ustar\0'
    h[263:265] = b'00'
    h[148:156] = b' ' * 8
    h[148:156] = ('%06o\0 ' % sum(h)).encode()
    body = bytes(h) + payload + b'\0' * ((512 - len(payload) % 512) % 512)
    return body + b'\0' * 1024


checks = 0


def expect_error(archive, err, rev=None, after=None, **kw):
    global checks
    before = archive.read_bytes()
    call(archive, 'update', revision=(rev_of(archive) if rev is None else rev), err=err, **kw)
    assert archive.read_bytes() == (before if after is None else after), archive
    assert not list(archive.parent.glob('.7zip-change-*'))
    checks += 1


with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp).resolve()
    os.chdir(root)
    plus = root / 'more.txt'
    plus.write_bytes(b'add')
    extra = root / 'bundle'
    extra.mkdir()
    (extra / 'empty').mkdir()
    (extra / 'doc.txt').write_bytes(b'data')

    pax = root / 'base-pax.tar'
    pax_names = build(pax, tarfile.PAX_FORMAT, ('in/Тест *.txt', 'in/Тест 1.txt', 'in/sub/deep/leaf.bin'))
    ustar = root / 'base-ustar.tar'
    ustar_names = build(ustar, tarfile.USTAR_FORMAT, ('in/Test 1.txt', 'in/Test 2.txt', 'in/sub/deep/leaf.bin'), True)
    long_path = 'd/' + 'y' * 110 + '/leaf.bin'
    gnu = root / 'base-gnu.tar'
    gnu_names = build(gnu, tarfile.GNU_FORMAT, ('in/Test 1.txt', 'in/Test 2.txt', 'in/sub/deep/leaf.bin'), True)

    variants = [('demo.tar', pax.read_bytes(), pax_names),
                ('demo.tar.gz', gzip.compress(pax.read_bytes()), pax_names),
                ('demo.tar.xz', lzma.compress(pax.read_bytes()), pax_names),
                ('ustar.tar', ustar.read_bytes(), ustar_names),
                ('gnu.tar', gnu.read_bytes(), gnu_names)]
    # Archives produced by the bundled engine, not only by Python.
    for name, flag in (('seven.tar.gz', '-tgzip'), ('seven.tar.xz', '-txz')):
        sp.run([cli, 'a', flag, '-bso0', '-bsp0', '--', str(root / name), str(pax)], check=True)
        variants.append((name, (root / name).read_bytes(), pax_names))

    for name, blob, names in variants:
        member, sent, deep = names
        a = root / name
        a.write_bytes(blob)
        os.chmod(a, 0o640)
        state = {'rev': call(a)['revision']}

        def update(action, err=None, **kw):
            before = a.read_bytes()
            result = call(a, 'update', revision=state['rev'], action=action, err=err, **kw)
            if err:
                if 'hook' not in kw:
                    assert a.read_bytes() == before
            else:
                state['rev'] = result['revision']
                assert state['rev']
                assert a.stat().st_mode & 0o777 == 0o640
            assert not list(root.glob('.7zip-change-*'))
            return result

        base = members(a)
        assert base['in/empty'].isdir() and base['empty2/child'].isdir()
        update('edit', members=[member], body=data(b'new!'))
        assert read(a, member) == b'new!' and read(a, sent) == b'keep' and read(a, deep) == b'nested'
        now = members(a)
        assert now[sent].mode == base[sent].mode and int(now[sent].mtime) == int(base[sent].mtime)
        assert now['in/empty'].isdir() and now['empty2/child'].isdir()

        update('rename', members=[member], name='renamed.txt')
        update('mkdir', name='Folder')
        update('create', prefix='Folder/', name='blank')
        update('add', prefix='Folder/', sources=[str(plus)])
        update('add', prefix='Folder/', sources=[str(extra)])
        now = members(a)
        assert now['Folder/blank'].isfile() and now['Folder/blank'].size == 0
        assert read(a, 'Folder/more.txt') == b'add' and read(a, 'Folder/bundle/doc.txt') == b'data'
        assert now['Folder/bundle/empty'].isdir()
        update('delete', members=['Folder'])
        now = members(a)
        assert not any(n == 'Folder' or n.startswith('Folder/') for n in now)
        update('delete', members=['in/renamed.txt'])
        assert read(a, sent) == b'keep' and read(a, deep) == b'nested'
        if name in ('ustar.tar', 'gnu.tar'):
            assert read(a, long_path) == b'long'
        assert members(a)['in/empty'].isdir() and members(a)['empty2/child'].isdir()
        independent(a)
        assert call(a)['revision'] == state['rev']
        checks += 1
        print('TAR OK', name)

    # Error paths. Every failing operation must preserve the original bytes.
    a = root / 'errors.tar.gz'
    a.write_bytes(gzip.compress(pax.read_bytes()))
    os.chmod(a, 0o640)
    rev = call(a)['revision']
    call(a, 'update', revision=rev, action='add', prefix='in/', sources=[str(plus)])
    expect_error(a, 'occupied', action='add', prefix='in/', sources=[str(plus)])
    expect_error(a, 'path', action='mkdir', name='../escape')
    expect_error(a, 'path special', action='add', prefix='in/', sources=[str(a)])
    stale = root / 'stale.txt'
    stale.write_bytes(b'before')
    expect_error(a, 'changed', action='add', sources=[str(stale)],
                 hook=lambda: stale.write_bytes(b'after'))
    assert stale.read_bytes() == b'after'
    expect_error(a, 'changed', action='delete', members=['in/Тест 1.txt'],
                 hook=lambda: a.write_bytes(b'new file'), after=b'new file')
    a.write_bytes(gzip.compress(pax.read_bytes()))
    os.chmod(a, 0o640)
    expect_error(a, 'cancel', action='delete', members=['in/Тест 1.txt'], ack=False)

    good = root / 'good.tar.gz'
    good.write_bytes(gzip.compress(pax.read_bytes()))
    os.chmod(good, 0o640)
    link = root / 'shortcut.tar.gz'
    link.symlink_to(good)
    expect_error(link, 'path readonly changed', action='mkdir', name='no')
    hard = root / 'hard.tar.gz'
    os.link(good, hard)
    expect_error(hard, 'readonly', action='mkdir', name='no')

    bad = root / 'crc.tar.gz'
    damaged = bytearray(good.read_bytes())
    damaged[-8] ^= 0xff
    bad.write_bytes(damaged)
    expect_error(bad, 'backend verify', action='mkdir', name='no')
    trunc = root / 'trunc.tar.xz'
    trunc.write_bytes(lzma.compress(pax.read_bytes())[:-40])
    expect_error(trunc, 'backend', action='mkdir', name='no')
    junk = root / 'junk.tar'
    junk.write_bytes(b'not a tar at all' * 512)
    expect_error(junk, 'backend', action='mkdir', name='no')

    for kind, err in (('sym', 'readonly'), ('hardlink', 'readonly'), ('fifo', 'readonly'), ('escape', 'path')):
        p = root / (kind + '.tar')
        with tarfile.open(p, 'w') as t:
            if kind == 'sym':
                entry(t, 'link', typ=tarfile.SYMTYPE, link='target')
            elif kind == 'hardlink':
                entry(t, 'target', b'x')
                entry(t, 'link', typ=tarfile.LNKTYPE, link='target')
            elif kind == 'fifo':
                entry(t, 'pipe', typ=tarfile.FIFOTYPE)
            else:
                entry(t, '../evil', b'x')
        expect_error(p, err, action='delete', members=['link'])

    sparse = root / 'sparse.tar'
    sparse.write_bytes(raw_tar('S'))
    expect_error(sparse, 'readonly', action='delete', members=['special'])
    oldgnu = root / 'paxsparse.tar'
    with tarfile.open(oldgnu, 'w', format=tarfile.PAX_FORMAT) as t:
        entry(t, 'in/plain.txt', b'x')
    raw = oldgnu.read_bytes()
    hdr = bytearray(raw[:512])
    hdr[0:20] = b'PaxHeaders/sparse\0\0\0'
    payload = b'25 GNU.sparse.major=1\n'
    hdr[124:136] = ('%011o\0' % len(payload)).encode()
    hdr[156] = ord('x')
    hdr[148:156] = b' ' * 8
    hdr[148:156] = ('%06o\0 ' % sum(hdr)).encode()
    pad = b'\0' * ((512 - len(payload) % 512) % 512)
    oldgnu.write_bytes(bytes(hdr) + payload + pad + raw[512:])
    expect_error(oldgnu, 'readonly', action='delete', members=['in/plain.txt'])

    # GUI update requests carry a private session directory next to the archive.
    session = root / '.7zip-session-test'
    session.mkdir(mode=0o700)
    os.chmod(session, 0o700)
    a = root / 'session.tar.gz'
    a.write_bytes(gzip.compress(pax.read_bytes()))
    os.chmod(a, 0o640)
    result = call(a, 'update', revision=call(a)['revision'], action='mkdir',
                  name='SessionDir', workspace=str(session))
    assert result['revision'] and not list(session.iterdir())
    assert members(a)['SessionDir'].isdir()
    print('TAR UPDATE OK', checks, 'cases')