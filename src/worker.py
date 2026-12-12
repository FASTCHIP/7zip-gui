"""Private JSON-lines worker. Only data and replies travel over pipes."""
import ctypes
import hashlib
import json
import os
from pathlib import Path
import shutil
import signal
import stat
import subprocess
import sys
import tempfile
import zlib

EXE = next((p for p in ('/usr/bin/7zz', '/usr/bin/7z') if os.access(p, os.X_OK)), '/usr/bin/7zz')
MAX_BYTES = 16 * 1024**3
MAX_COUNT = 50000
CHUNK = 256 * 1024
libc = ctypes.CDLL(None, use_errno=True)


def send(**fields):
    print(json.dumps(fields, ensure_ascii=True), flush=True)


def require(ok, message):
    if not ok:
        raise ValueError(message)


def leaf(name):
    return name not in ('', '.', '..') and '/' not in name and '\0' not in name


def check_path(path):
    require(path.is_absolute() and '..' not in path.parts, 'path')
    return path


def run7(args, password='', sink=None, cap=16*1024**2):
    # No password in argv/environment, no shell, no archive-controlled output paths.
    require(not any(c in password for c in '\r\n\0') and len(password.encode()) <= 1024, 'password')
    payload = (password+'\n').encode() if password else b''
    p = subprocess.Popen([EXE, *args], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                         stderr=subprocess.DEVNULL, env={**os.environ, 'LC_ALL':'C.UTF-8'})
    assert p.stdin is not None and p.stdout is not None
    data = bytearray()
    size = 0
    try:
        try:
            if payload:
                p.stdin.write(payload)
            p.stdin.close()
        except BrokenPipeError:
            pass
        while True:
            buf = p.stdout.read(CHUNK)
            if not buf:
                break
            size += len(buf)
            require(size <= cap, 'limit')
            if sink:
                sink.write(buf)
            else:
                data.extend(buf)
        require(p.wait() == 0, 'backend')
        if sink:
            require(size == cap, 'size')
        return data.decode('utf-8', 'strict')
    finally:
        if p.poll() is None:
            p.kill()
        p.wait()
        p.stdout.close()


def listing(archive, password, count):
    text = run7(['l','-ba','-slt','-sccUTF-8','-bsp0','--',str(archive)], password)
    results, seen = [], set()
    for block in text.split('\n\n'):
        fields = {}
        for line in block.splitlines():
            if not line or line == 'Enter password:':
                continue
            key, sep, value = line.partition(' = ')
            require(sep and key not in fields, 'listing')
            fields[key] = value
        if not fields:
            continue
        name = fields.get('Path', '')
        parts = name.split('/')
        require(len(parts) <= 128 and all(map(leaf, parts)) and name not in seen, 'path')
        seen.add(name)
        require(len(seen) <= count, 'limit')
        attr = fields.get('Attributes', '')
        mode = fields.get('Mode', '') or attr.split(' ')[-1]
        folder = fields.get('Folder') == '+' or attr.startswith('D') or mode.startswith('d')
        size = fields.get('Size', '')
        require(size.isdecimal() and len(size) <= 19, 'listing')
        results.append(dict(path=name, size=int(size), folder=folder,
                            link=bool(fields.get('Symbolic Link') or fields.get('Hard Link') or mode.startswith('l')),
                            modified=fields.get('Modified','')[:19], encrypted=fields.get('Encrypted')=='+'))
    return results


class Publisher:
    def __init__(self, policy=None, protected=()):
        self.policy = policy
        self.protected = set(protected)
        self.skipped = 0

    def decide(self, dest):
        if self.policy:
            return self.policy
        send(conflict=str(dest))
        reply = json.loads(sys.stdin.readline())
        action = reply.get('action')
        require(action in ('replace','rename','skip'), 'cancel')
        if reply.get('all'):
            self.policy = action
        return action

    def publish(self, src, dest):
        if src.is_dir() and not dest.is_symlink() and dest.is_dir():
            for path in list(src.iterdir()):
                self.publish(path, dest/path.name)
            return
        if os.path.lexists(dest):
            choice = self.decide(dest)
            if choice == 'skip':
                self.skipped += 1
                return
            if choice == 'replace':
                require(not src.is_dir() and not dest.is_symlink() and dest.is_file()
                        and dest not in self.protected, 'replace')
                os.replace(src, dest)
                return
            require(choice == 'rename', 'cancel')
            number, original = 1, dest
            while os.path.lexists(dest):
                dest = original.with_name(f'{original.stem} ({number}){original.suffix}')
                number += 1
        if libc.renameat2(-100, os.fsencode(src), -100, os.fsencode(dest), 1):
            raise OSError(ctypes.get_errno(), 'rename')


def fingerprint(p):
    st = p.lstat()
    return st.st_dev, st.st_ino, st.st_size, st.st_mtime_ns, st.st_ctime_ns


def copy_tree(src, dest, snapshot):
    mode = src.lstat().st_mode
    if stat.S_ISDIR(mode):
        dest.mkdir(mode=0o700)
        for child in src.iterdir():
            copy_tree(child, dest/child.name, snapshot)
        snapshot.append((src, None))
        return
    require(stat.S_ISREG(mode), 'special')
    before = fingerprint(src)
    with open(src, 'rb', opener=lambda p, f: os.open(p, f|os.O_NOFOLLOW)) as inp, dest.open('xb') as out:
        shutil.copyfileobj(inp, out, CHUNK)
        out.flush()
        os.fsync(out.fileno())
    require(before == fingerprint(src), 'changed')
    shutil.copystat(src, dest, follow_symlinks=False)
    dest.chmod(stat.S_IMODE(mode) & 0o777)
    snapshot.append((src, before))


def transfer(paths, dest, stage, pub, move):
    require(len({src.name for src in paths}) == len(paths), 'path')
    for src in paths:
        require(not src.is_symlink() and src.exists() and src.name, 'special')
        real = src.resolve()
        require(not dest.is_relative_to(real) and real != dest/src.name, 'path')
        require(not any(real != q.resolve() and real.is_relative_to(q.resolve()) for q in paths), 'path')
    for i, src in enumerate(paths):
        send(progress=i*100//len(paths))
        snapshot = []
        tmp = stage/str(i)
        copy_tree(src, tmp, snapshot)
        old = pub.skipped
        pub.publish(tmp, dest/src.name)
        # Never recursively remove sources: skip the entire source on a partial merge.
        if move and old == pub.skipped:
            for child, before in snapshot:
                if before is None:
                    child.rmdir()
                else:
                    require(before == fingerprint(child), 'changed')
                    child.unlink()


def extract(archive, password, request, dest, stage, pub):
    cap = min(MAX_BYTES, request.get('limit', MAX_BYTES))
    count = min(MAX_COUNT, request.get('count', MAX_COUNT))
    original = fingerprint(archive)
    items = listing(archive, password, count)
    members = set(request.get('members', []))
    if members:
        items = [e for e in items if e['path'] in members or
                 any(str(parent) in members for parent in Path(e['path']).parents)]
        require(items, 'changed')
    total = sum(e['size'] for e in items)
    require(total <= cap and total + 64*1024**2 <= shutil.disk_usage(dest).free, 'limit')
    nodes = set()
    last = -1
    for i,e in enumerate(items):
        require(not e['link'], 'special')
        path = stage/e['path']
        for part in [path, *path.relative_to(stage).parents]:
            nodes.add(stage/part)
            require(len(nodes) <= count+1, 'limit')
        percent = i*100//len(items)
        if percent != last:
            send(progress=percent)
            last = percent
        if e['folder']:
            path.mkdir(parents=True, exist_ok=True)
            continue
        path.parent.mkdir(parents=True, exist_ok=True)
        with path.open('xb') as f:
            run7(['x','-so','-spd','-ssc','-bsp0','--',str(archive),e['path']], password, f, e['size'])
    require(original == fingerprint(archive), "changed")
    for path in list(stage.iterdir()):
        pub.publish(path, dest/path.name)


def run(req):
    op = req['op']
    paths = [check_path(Path(p)) for p in req['paths']]
    require(paths and len(paths)==len(set(paths)), 'path')
    first = paths[0]
    pw = req.get('password','')
    if op in ('list','test','extract'):
        require(first.is_file(), 'special')
    if op=='list':
        return dict(items=listing(first,pw,MAX_COUNT))
    if op=='test':
        run7(['t','-bso0','-bsp0','--',str(first)],pw)
        return {}
    if op=='benchmark':
        return dict(text=run7(['b']))
    if op=='hash':
        require(first.is_file(), 'special')
        algo = req['name'].lower().replace('-','')
        h = None if algo=='crc32' else hashlib.new(algo)
        crc = 0
        with first.open('rb') as f:
            for data in iter(lambda:f.read(CHUNK),b''):
                if h: h.update(data)
                else: crc = zlib.crc32(data,crc)
        return dict(text=h.hexdigest().upper() if h else f'{crc:08X}')
    base = check_path(Path(req['dest']))
    require(not base.is_symlink() and base.is_dir(),'path')
    dest = base.resolve(strict=True)
    pub = Publisher(req.get('policy'),[p.resolve() for p in paths])
    with tempfile.TemporaryDirectory(prefix='.7zip-',dir=dest) as tmp:
        stage = Path(tmp)
        if op=='extract':
            extract(first,pw,req,dest,stage,pub)
        elif op=='add':
            name = req['name']
            require(leaf(name) and name.lower().endswith(('.7z','.zip')), 'format')
            require(not any(dest.is_relative_to(p.resolve()) for p in paths), 'path')
            zipfile = name.lower().endswith('.zip')
            args = ['a','-snl','-spd','-sae','-bso0','-bsp0','-tzip' if zipfile else '-t7z']
            if pw:
                args += ['-p', '-mem=AES256' if zipfile else '-mhe=on']
            run7([*args,'--',str(stage/name),*map(str,paths)],pw)
            if pw:
                info = run7(['l','-slt','-ba','--',str(stage/name)],pw)
                require(('Method = AES-256' if zipfile else '7zAES:') in info and 'Encrypted = +' in info,'encryption')
                run7(['t','-bso0','--',str(stage/name)],pw)
            pub.publish(stage/name,dest/name)
        else:
            require(op in ('copy','move'),'operation')
            transfer(paths,dest,stage,pub,op=='move')
    return dict(skipped=pub.skipped)


def cancel(*args):
    raise InterruptedError('cancel')


if __name__ == '__main__':
    signal.signal(signal.SIGTERM, cancel)
    try:
        send(done=True, **run(json.loads(sys.stdin.readline())))
    except (InterruptedError,KeyboardInterrupt):
        send(error='cancel')
    except ValueError as exc:
        send(error=str(exc) if str(exc).isalpha() else 'listing')
    except Exception as exc:
        send(error='io', detail=type(exc).__name__)
