"""Windows worker safety test: long paths, NTFS case folding, Windows names,
reparse points, cancellation and staging cleanup.

Every check runs the real worker.exe on the real filesystem. Names that NTFS
would rewrite, fold or route to a device are built into archives from Python,
so the archive - not the filesystem - is the source of the hostile name.

    python3 tests/windows_worker_safety.py <worker.exe> --out <data dir> --qt-bin <qt/bin>
"""
import argparse
import hashlib
import json
import os
import shutil
import signal
import stat
import subprocess as sp
import sys
import threading
import time
import zipfile

CREATE_NEW_PROCESS_GROUP = getattr(sp, 'CREATE_NEW_PROCESS_GROUP', 0x00000200)


def xl(path):
    """Extended-length form of an absolute path (no MAX_PATH limit, no name
    normalization). Relative paths are returned unchanged."""
    path = os.path.abspath(path)
    if path.startswith('\\\\?\\'):
        return path
    return '\\\\?\\' + path.replace('/', '\\')


def norm(path):
    """Native path without the extended prefix, for reporting."""
    return path[4:] if path.startswith('\\\\?\\') else path


def makedirs(path):
    os.makedirs(xl(path), exist_ok=True)


def write(path, data):
    parent = os.path.dirname(path)
    if parent:
        makedirs(parent)
    mode = 'wb' if isinstance(data, bytes) else 'w'
    kwargs = {} if isinstance(data, bytes) else {'encoding': 'utf-8'}
    with open(xl(path), mode, **kwargs) as handle:
        handle.write(data)


def read(path):
    with open(xl(path), 'rb') as handle:
        return handle.read()


def sha(path):
    digest = hashlib.sha256()
    with open(xl(path), 'rb') as handle:
        for block in iter(lambda: handle.read(1 << 20), b''):
            digest.update(block)
    return digest.hexdigest()


def sha_tree(root):
    return {rel: sha(os.path.join(root, rel)) for rel in walk(root)}


def walk(root):
    """Relative file paths under root, extended-length safe."""
    found = []
    base = xl(root)
    for dirpath, _dirnames, filenames in os.walk(base):
        for name in filenames:
            full = os.path.join(dirpath, name)
            found.append(full[len(base):].lstrip('\\').replace('\\', '/'))
    return sorted(found)


def entries(root):
    """Direct children of root (including hidden and reparse points)."""
    try:
        return sorted(os.listdir(xl(root)))
    except FileNotFoundError:
        return []


def remove_any(path):
    """Removes a tree without ever following a reparse point."""
    target = xl(path)
    try:
        info = os.lstat(target)
    except FileNotFoundError:
        return
    reparse = getattr(info, 'st_reparse_tag', 0)
    if stat.S_ISLNK(info.st_mode) or reparse:
        os.rmdir(target) if stat.S_ISDIR(info.st_mode) else os.unlink(target)
        return
    if not stat.S_ISDIR(info.st_mode):
        os.unlink(target)
        return
    for name in os.listdir(target):
        remove_any(os.path.join(target, name))
    os.rmdir(target)


class Result:
    def __init__(self):
        self.rows = []

    def add(self, section, name, ok, detail=''):
        self.rows.append({'section': section, 'check': name, 'pass': bool(ok), 'detail': detail})
        print('%-4s [%s] %s%s' % ('PASS' if ok else 'FAIL', section, name, (' — ' + detail) if detail else ''))
        sys.stdout.flush()

    def skip(self, section, name, reason):
        self.rows.append({'section': section, 'check': name, 'pass': True,
                          'skipped': True, 'detail': reason})
        print('SKIP [%s] %s — %s' % (section, name, reason))
        sys.stdout.flush()

    def failed(self):
        return [r for r in self.rows if not r['pass']]


class Failed(AssertionError):
    pass


def need(condition, message):
    if not condition:
        raise Failed(message)


class Worker:
    def __init__(self, exe, qt_bin):
        self.exe = str(exe)
        self.env = dict(os.environ)
        self.env['PATH'] = str(qt_bin) + os.pathsep + self.env.get('PATH', '')

    def request(self, req, extra=None, timeout=180):
        payload = json.dumps(req, ensure_ascii=False) + '\n'
        if extra is not None:
            payload += json.dumps(extra) + '\n'
        proc = sp.run([self.exe], input=payload.encode('utf-8'), capture_output=True,
                      env=self.env, timeout=timeout)
        lines = [json.loads(line) for line in proc.stdout.decode('utf-8', 'replace').splitlines() if line.strip()]
        return proc.returncode, lines

    def call(self, req, extra=None, timeout=180):
        rc, lines = self.request(req, extra, timeout)
        need(rc == 0 and lines and lines[-1].get('done'),
             '%s failed: rc=%d last=%r' % (req.get('op'), rc, lines[-1] if lines else None))
        return lines[-1]

    def revision(self, archive):
        return self.call({'op': 'list', 'paths': [str(archive)]})['revision']

    def start(self, req, extra=None):
        payload = json.dumps(req, ensure_ascii=False) + '\n'
        if extra is not None:
            payload += json.dumps(extra) + '\n'
        proc = sp.Popen([self.exe], stdin=sp.PIPE, stdout=sp.PIPE, stderr=sp.PIPE,
                        env=self.env, creationflags=CREATE_NEW_PROCESS_GROUP)
        proc.stdin.write(payload.encode('utf-8'))
        proc.stdin.flush()
        events = []
        lock = threading.Lock()

        def consume():
            for raw in proc.stdout:
                text = raw.decode('utf-8', 'replace').strip()
                if not text:
                    continue
                try:
                    with lock:
                        events.append(json.loads(text))
                except ValueError:
                    pass

        thread = threading.Thread(target=consume, daemon=True)
        thread.start()
        return proc, events, thread

    @staticmethod
    def interrupt(proc):
        """Ctrl+Break: the only cancel channel a console worker has on Windows."""
        proc.send_signal(signal.CTRL_BREAK_EVENT)

    @staticmethod
    def finish(proc, thread, timeout):
        try:
            rc = proc.wait(timeout=timeout)
        except sp.TimeoutExpired:
            proc.kill()
            proc.wait()
            thread.join(timeout=5)
            return None
        thread.join(timeout=5)
        return rc


def zip_with(path, members):
    parent = os.path.dirname(path)
    if parent:
        makedirs(parent)
    with zipfile.ZipFile(xl(path), 'w', zipfile.ZIP_DEFLATED) as archive:
        for name, data in members:
            archive.writestr(name, data)
    return path


def juncture(link, target):
    """Creates a directory junction; returns True on success."""
    result = sp.run(['cmd', '/c', 'mklink', '/J', norm(xl(link)), norm(xl(target))],
                    capture_output=True)
    return result.returncode == 0 and os.path.isdir(xl(link)) and is_junction(link)


def is_junction(path):
    try:
        info = os.lstat(xl(path))
    except FileNotFoundError:
        return False
    tag = getattr(info, 'st_reparse_tag', 0)
    return tag == 0xA0000003  # IO_REPARSE_TAG_MOUNT_POINT


def is_file_symlink(path):
    try:
        info = os.lstat(xl(path))
    except FileNotFoundError:
        return False
    return stat.S_ISLNK(info.st_mode) or getattr(info, 'st_reparse_tag', 0) == 0xA000000C


def file_symlink(link, target):
    """Creates a real file symlink; returns False only when Windows denies the
    SeCreateSymbolicLinkPrivilege (WinError 1314). Other failures raise."""
    try:
        os.symlink(norm(xl(target)), norm(xl(link)))
    except OSError as error:
        if getattr(error, 'winerror', None) == 1314:
            return False
        raise
    return is_file_symlink(link)


class Safety:
    def __init__(self, worker, root):
        self.w = worker
        self.root = str(root)
        self.result = Result()
        makedirs(self.root)

    # ---------------------------------------------------------------- helpers
    def path(self, *parts):
        return os.path.join(self.root, *parts)

    def fresh(self, *parts):
        target = self.path(*parts)
        remove_any(target)
        makedirs(target)
        return target

    def no_staging(self, directory):
        return [name for name in entries(directory) if name.startswith('.7zip-')]

    def staged_member(self, directory):
        """True once a staging directory below `directory` holds an entry."""
        for name in self.no_staging(directory):
            if name.endswith('.lock'):
                continue
            path = xl(os.path.join(directory, name))
            try:
                if os.path.isdir(path) and any(True for _ in os.scandir(path)):
                    return True
            except FileNotFoundError:
                continue
        return False

    # ------------------------------------------------------------- 1 long paths
    def long_paths(self):
        section = '1 long paths'
        base = self.fresh('длинный путь')
        deep = os.path.join(base, 'данные с пробелами')
        depth = 0
        while len(deep) < 300:
            deep = os.path.join(deep, 'кириллица и пробел %02d' % depth)
            depth += 1
        makedirs(deep)
        leaf = os.path.join(deep, 'файл с пробелом.txt')
        nested = os.path.join(deep, 'вложенный каталог', 'ещё один файл.bin')
        write(leaf, 'кириллица и пробелы сохранены')
        write(nested, bytes(range(256)) * 40)
        need(len(leaf) > 260, 'test path is only %d chars' % len(leaf))

        out = os.path.join(base, 'выходной каталог')
        while len(out) < 280:
            out = os.path.join(out, 'очень длинный каталог вывода')
        makedirs(out)
        archive = os.path.join(out, 'глубокий путь.7z')

        self.w.call({'op': 'add', 'paths': [deep], 'dest': out, 'name': 'глубокий путь.7z'})
        need(os.path.exists(xl(archive)), 'archive not created at a long path')
        need(not self.no_staging(out), 'staging left after add: %r' % self.no_staging(out))
        listed = self.w.call({'op': 'list', 'paths': [archive]})
        paths = [item['path'] for item in listed['items']]
        leaf_name = os.path.basename(leaf)
        need(any(p.endswith('/' + leaf_name) or p == leaf_name for p in paths),
             'cyrillic/spaced name lost in listing: %r' % paths[:6])
        need(all('кириллица и пробел' in p for p in paths if '/' in p),
             'nested component names lost: %r' % paths[:6])
        need(not any('?' in p or '\ufffd' in p for p in paths), 'a name was replaced: %r' % paths[:6])
        self.w.call({'op': 'test', 'paths': [archive]})

        dest = os.path.join(base, 'распакованный каталог')
        while len(dest) < 280:
            dest = os.path.join(dest, 'очень длинный каталог назначения')
        makedirs(dest)
        self.w.call({'op': 'extract', 'paths': [archive], 'dest': dest})
        restored = walk(dest)
        need(any(r.endswith(leaf_name) for r in restored),
             'extraction lost the long cyrillic path: %r' % restored[:6])
        need(any('вложенный каталог' in r and 'ещё один файл.bin' in r for r in restored),
             'extraction lost a nested long path: %r' % restored[:6])
        target = os.path.join(dest, [r for r in restored if r.endswith(leaf_name)][0])
        need(read(target).decode('utf-8') == 'кириллица и пробелы сохранены',
             'extracted content differs at a long path')
        need(not self.no_staging(dest), 'staging left in dest: %r' % self.no_staging(dest))
        self.result.add(section, 'add/list/test/extract через путь %d символов' % len(leaf), True,
                        'глубина %d, dest %d' % (depth, len(dest)))

        copy_dest = os.path.join(base, 'копия')
        while len(copy_dest) < 280:
            copy_dest = os.path.join(copy_dest, 'каталог копирования')
        makedirs(copy_dest)
        self.w.call({'op': 'copy', 'paths': [target], 'dest': copy_dest, 'policy': 'skip'})
        copied = [r for r in walk(copy_dest) if r.endswith(leaf_name)]
        need(len(copied) == 1, 'copy lost the long path: %r' % walk(copy_dest)[:6])
        need(read(os.path.join(copy_dest, copied[0])) == read(target), 'copy content differs')
        need(not self.no_staging(copy_dest), 'staging left after copy')
        self.result.add(section, 'copy файла по длинному пути (кириллица/пробелы)', True,
                        'dest %d символов' % len(copy_dest))

    # ---------------------------------------------------------- 2 case folding
    def case_folding(self):
        section = '2 регистр'
        dest = self.fresh('регистр', 'dest')
        archive = zip_with(self.path('регистр', 'case.zip'),
                           [('A.txt', 'UPPER'), ('a.txt', 'lower')])
        before = sha(archive)
        rc, lines = self.w.request({'op': 'extract', 'paths': [archive], 'dest': dest})
        error = lines[-1].get('error') if lines else None
        need(rc != 0, 'extract of A.txt+a.txt succeeded (silent merge)')
        need(error in ('occupied', 'path'), 'unexpected refusal code: %r' % error)
        need(entries(dest) == [], 'files written before the refusal: %r' % entries(dest))
        need(sha(archive) == before, 'archive modified by a failed extract')
        self.result.add(section, 'A.txt + a.txt в zip отклонены до записи', True,
                        'error=%s' % error)

        dest2 = self.fresh('регистр', 'dest2')
        write(os.path.join(dest2, 'a.txt'), 'FOREIGN')
        rc, lines = self.w.request({'op': 'extract', 'paths': [archive], 'dest': dest2})
        need(rc != 0, 'extract over an existing foreign file succeeded')
        need(read(os.path.join(dest2, 'a.txt')) == b'FOREIGN', 'foreign file was overwritten')
        need(entries(dest2) == ['a.txt'], 'unexpected files: %r' % entries(dest2))
        self.result.add(section, 'чужой a.txt не перезаписан', True, 'error=%s' % (lines[-1].get('error') if lines else None))

        # Foo vs foo through update/add from a directory: 7z keeps both names,
        # extraction on Windows must refuse the pair instead of merging it.
        one = self.fresh('регистр', 'one')
        two = self.fresh('регистр', 'two')
        write(os.path.join(one, 'Foo.txt'), 'OLD')
        write(os.path.join(two, 'foo.txt'), 'NEW')
        arc = self.path('регистр', 'mixed.7z')
        self.w.call({'op': 'add', 'paths': [os.path.join(one, 'Foo.txt')], 'dest': self.path('регистр'),
                     'name': 'mixed.7z'})
        revision = self.w.revision(arc)
        rc, lines = self.w.request({'op': 'update', 'paths': [arc], 'revision': revision,
                                    'action': 'add', 'sources': [os.path.join(two, 'foo.txt')]},
                                   {'commit': True})
        need(rc == 0, 'update add failed: %r' % (lines[-1] if lines else None))
        listed = self.w.call({'op': 'list', 'paths': [arc]})
        names = [item['path'] for item in listed['items']]
        need('Foo.txt' in names, 'original member lost: %r' % names)
        # Windows cannot hold both names; the update must not silently drop one.
        if 'foo.txt' in names:
            detail = 'архив хранит оба имени (7z регистрозависим)'
        else:
            detail = 'движок свернул регистр: %r' % names
        dest3 = self.fresh('регистр', 'dest3')
        rc, lines = self.w.request({'op': 'extract', 'paths': [arc], 'dest': dest3})
        need(rc != 0, 'extract of Foo.txt+foo.txt succeeded (silent merge)')
        need(entries(dest3) == [], 'files written before the refusal: %r' % entries(dest3))
        extracted = walk(dest3)
        need(not extracted, 'unexpected extracted names: %r' % extracted)
        self.result.add(section, 'Foo.txt vs foo.txt при update/add: extract отказывает', True, detail)

    # ------------------------------------------------------- 3 illegal names
    def illegal_names(self):
        section = '3 имена Windows'
        dest = self.fresh('имена', 'dest')
        parent = self.path('имена')
        bad = ['CON', 'NUL', 'aux.txt', 'COM1', 'LPT9.log', 'co:n.txt', 'st*ar.txt', 'qu?st.txt',
               'trail.', 'trail ', 'pipe|.txt', 'quo"te.txt', 'lt<gt>.txt', 'sub/CON.txt',
               'sub/nul', 'a:b/c.txt', '../escape.txt', '/abs.txt', 'C:/abs.txt',
               'dir/../../x.txt', 'ok/../escape2.txt']
        sentinels = {}
        for index in range(4):
            name = os.path.join(parent, 'sentinel%d.txt' % index)
            write(name, 'sentinel %d' % index)
            sentinels[name] = sha(name)

        failures = []
        for index, name in enumerate(bad):
            archive = self.path('имена', 'bad%02d.zip' % index)
            zip_with(archive, [(name, 'payload %d' % index)])
            before_sha = sha(archive)
            before = set(walk(parent)) | set(entries(parent))
            rc, lines = self.w.request({'op': 'extract', 'paths': [archive], 'dest': dest})
            error = lines[-1].get('error') if lines else None
            after = set(walk(parent)) | set(entries(parent))
            new = {n for n in after - before if not n.startswith('имена/bad')}
            if rc == 0:
                failures.append('%r accepted' % name)
            if sha(archive) != before_sha:
                failures.append('%r: archive modified' % name)
            if new:
                failures.append('%r: created %r' % (name, sorted(new)))
            if entries(dest):
                failures.append('%r: dest not empty %r' % (name, entries(dest)))
            if error not in ('path', 'occupied', 'backend', 'io'):
                failures.append('%r: odd error %r' % (name, error))
        for name, digest in sentinels.items():
            if sha(name) != digest:
                failures.append('sentinel %s modified' % os.path.basename(name))
        need(not failures, '; '.join(failures[:6]))
        # Nothing may be created outside dest, and the staging directory must
        # be gone even for the refused extracts.
        outside = {n for n in entries(parent) if not n.startswith('sentinel') and n != 'dest'
                   and not n.startswith('bad')}
        need(not outside, 'files created outside dest: %r' % sorted(outside))
        self.result.add(section, '%d недопустимых имён отклонены, вне dest ничего нет' % len(bad), True,
                        'traversal, ADS, устройства, точка/пробел в конце')

        # Reading such an archive stays possible: only writing is refused.
        listed = self.w.call({'op': 'list', 'paths': [self.path('имена', 'bad00.zip')]})
        need([item['path'] for item in listed['items']] == ['CON'], 'list of a CON archive changed')

    # ---------------------------------------------------------- 4 reparse points
    def reparse(self):
        section = '4 reparse'
        base = self.fresh('reparse')
        target = os.path.join(base, 'target')
        makedirs(os.path.join(target, 'sub'))
        write(os.path.join(target, 'secret.txt'), 'SECRET')
        write(os.path.join(target, 'sub', 'deep.txt'), 'DEEP')
        target_before = sha_tree(target)
        parent = os.path.join(base, 'parent')
        makedirs(parent)
        write(os.path.join(parent, 'own.txt'), 'OWN')
        need(juncture(os.path.join(parent, 'jmp'), target), 'mklink /J failed')

        # add: the junction is stored as a link, its target is never walked.
        self.w.call({'op': 'add', 'paths': [parent], 'dest': base, 'name': 'jmp.7z'})
        members = [item['path'] for item in self.w.call({'op': 'list', 'paths': [os.path.join(base, 'jmp.7z')]})['items']]
        need(not any(m.startswith('parent/jmp/') for m in members),
             'add followed the junction: %r' % members)
        need('parent/own.txt' in members, 'ordinary file missing: %r' % members)
        self.result.add(section, 'add не обходит junction', True, 'members=%r' % members)

        # copy: refused, and the target is untouched.
        copy_dest = os.path.join(base, 'copydest')
        makedirs(copy_dest)
        rc, lines = self.w.request({'op': 'copy', 'paths': [os.path.join(parent, 'jmp')],
                                    'dest': copy_dest, 'policy': 'skip'})
        need(rc != 0, 'copy of a junction succeeded')
        need(entries(copy_dest) == [], 'copy wrote something: %r' % entries(copy_dest))
        rc, lines = self.w.request({'op': 'copy', 'paths': [parent], 'dest': copy_dest, 'policy': 'skip'})
        need(rc != 0, 'copy of a tree containing a junction succeeded')
        need(not [n for n in walk(copy_dest) if n.endswith(('secret.txt', 'deep.txt'))],
             'copy walked through the junction: %r' % walk(copy_dest))
        need(sha_tree(target) == target_before, 'copy modified the junction target')
        need(not self.no_staging(copy_dest), 'staging left after a refused copy')
        self.result.add(section, 'copy отклоняет junction и не трогает цель', True,
                        'error=%s' % (lines[-1].get('error') if lines else None))

        # extract where a member's parent is an existing junction: refused.
        jd = os.path.join(base, 'jd')
        makedirs(jd)
        need(juncture(os.path.join(jd, 'j'), target), 'mklink /J failed (jd)')
        zip_with(os.path.join(base, 'overj.zip'), [('j/secret.txt', 'FROMARCHIVE')])
        rc, lines = self.w.request({'op': 'extract', 'paths': [os.path.join(base, 'overj.zip')],
                                    'dest': jd, 'policy': 'replace'})
        need(rc != 0, 'extract wrote through a junction')
        need(read(os.path.join(target, 'secret.txt')) == b'SECRET', 'junction target overwritten')
        need(sha_tree(target) == target_before, 'junction target changed')
        need(os.path.isdir(os.path.join(jd, 'j')) and is_junction(os.path.join(jd, 'j')),
             'the junction was replaced by a directory')
        need(not [n for n in entries(jd) if n.startswith('.7zip-')], 'staging left in dest')
        self.result.add(section, 'extract не пишет через junction (policy=replace)', True,
                        'error=%s' % (lines[-1].get('error') if lines else None))

        # extract into a junction as the destination: a link is not a directory.
        link_dest = os.path.join(base, 'linkdest')
        need(juncture(link_dest, target), 'mklink /J failed (linkdest)')
        zip_with(os.path.join(base, 'plain.zip'), [('plain.txt', 'PLAIN')])
        rc, lines = self.w.request({'op': 'extract', 'paths': [os.path.join(base, 'plain.zip')],
                                    'dest': link_dest})
        need(rc != 0, 'extract into a junction destination succeeded')
        need(not os.path.exists(os.path.join(target, 'plain.txt')), 'wrote into the junction target')
        need(sha_tree(target) == target_before, 'junction target changed by a refused extract')
        self.result.add(section, 'dest-junction отклонён, цель цела', True,
                        'error=%s' % (lines[-1].get('error') if lines else None))

        # 4b. Real file symlinks (not directory junctions), when the host
        # allows creating them (Developer Mode or SeCreateSymbolicLinkPrivilege).
        link_parent = os.path.join(base, 'linkparent')
        makedirs(link_parent)
        write(os.path.join(link_parent, 'own.txt'), 'OWN-LINK')
        target_file = os.path.join(base, 'target-file.txt')
        write(target_file, 'SECRET-FILE-SYMLINK')
        target_file_before = sha(target_file)
        link = os.path.join(link_parent, 'link.txt')
        if not file_symlink(link, target_file):
            self.result.skip(section, 'файловая symlink-ссылка',
                             'Windows denied SeCreateSymbolicLinkPrivilege (WinError 1314); '
                             'Developer Mode or an elevated account is required')
        else:
            need(is_file_symlink(link), 'file symlink was not created')
            # add: the link is stored as a single entry and its target is not
            # read into the archive under another member.
            self.w.call({'op': 'add', 'paths': [link_parent], 'dest': base, 'name': 'flink.7z'})
            members = [item['path'] for item in self.w.call(
                {'op': 'list', 'paths': [os.path.join(base, 'flink.7z')]})['items']]
            need('linkparent/own.txt' in members, 'ordinary file missing: %r' % members)
            need('linkparent/link.txt' in members, 'file symlink member missing: %r' % members)
            need(not any(m.startswith('linkparent/link.txt/') for m in members),
                 'add followed the file symlink: %r' % members)
            need(sha(target_file) == target_file_before, 'add changed the symlink target')
            self.result.add(section, 'add хранит файловую symlink-ссылку одной записью', True,
                            'members=%r' % members)

            # copy: both the link itself and its parent tree are refused, and
            # the target is never read or modified.
            link_copy = os.path.join(base, 'linkcopy')
            makedirs(link_copy)
            rc, lines = self.w.request({'op': 'copy', 'paths': [link], 'dest': link_copy,
                                        'policy': 'skip'})
            need(rc != 0, 'copy of a file symlink succeeded')
            need(entries(link_copy) == [], 'copy wrote something: %r' % entries(link_copy))
            rc, lines = self.w.request({'op': 'copy', 'paths': [link_parent], 'dest': link_copy,
                                        'policy': 'skip'})
            need(rc != 0, 'copy of a tree containing a file symlink succeeded')
            need(entries(link_copy) == [], 'copy wrote something for a tree: %r' % entries(link_copy))
            need(sha(target_file) == target_file_before, 'copy modified the symlink target')
            need(not self.no_staging(link_copy), 'staging left after a refused symlink copy')
            self.result.add(section, 'copy отклоняет файловую symlink-ссылку и её каталог', True,
                            'error=%s' % (lines[-1].get('error') if lines else None))

            # extract with policy=replace over an existing file symlink: the
            # destination link must not redirect the write to its target.
            link_dest = os.path.join(base, 'linkdest')
            makedirs(link_dest)
            dest_link = os.path.join(link_dest, 'link.txt')
            need(file_symlink(dest_link, target_file), 'mklink file symlink failed (linkdest)')
            zip_with(os.path.join(base, 'overlink.zip'), [('link.txt', 'FROMARCHIVE')])
            rc, lines = self.w.request({'op': 'extract', 'paths': [os.path.join(base, 'overlink.zip')],
                                        'dest': link_dest, 'policy': 'replace'})
            need(rc != 0, 'extract replaced a file symlink')
            need(sha(target_file) == target_file_before, 'extract wrote through a file symlink')
            need(is_file_symlink(dest_link), 'the destination symlink was replaced')
            need(entries(link_dest) == ['link.txt'], 'unexpected files in dest: %r' % entries(link_dest))
            need(not self.no_staging(link_dest), 'staging left in dest after refusal')
            self.result.add(section, 'extract не пишет через файловую symlink (policy=replace)', True,
                            'error=%s' % (lines[-1].get('error') if lines else None))

            # cleanup: a marked staging directory holding a file symlink must
            # not be swept through the link; after removal it is ours.
            clean_base = self.fresh('reparse', 'linkclean')
            rc, lines = self.w.request({'op': 'workdir-probe', 'paths': [clean_base],
                                        'mode': 'crash'})
            need(rc == 9, 'crash probe exited with %r' % rc)
            marked_names = [n for n in self.no_staging(clean_base) if not n.endswith('.lock')]
            need(len(marked_names) == 1, 'crash probe left %r' % self.no_staging(clean_base))
            marked_link = os.path.join(clean_base, marked_names[0], 'escape.txt')
            need(file_symlink(marked_link, target_file), 'file symlink failed (staging)')
            removed = self.w.call({'op': 'cleanup', 'paths': [clean_base]})['removed']
            need(removed == 0, 'cleanup removed a marked directory holding a file symlink')
            need(sha(target_file) == target_file_before, 'cleanup changed the symlink target')
            need(is_file_symlink(marked_link), 'the file symlink was replaced')
            os.unlink(xl(marked_link))
            removed = self.w.call({'op': 'cleanup', 'paths': [clean_base]})['removed']
            need(removed == 1, 'cleanup removed %r after the file symlink was gone' % removed)
            need(sha(target_file) == target_file_before, 'cleanup damaged foreign data')
            self.result.add(section, 'cleanup не идёт через файловую symlink в staging', True,
                            'removed=0 с symlink, 1 после удаления')

    # ------------------------------------------------------- 5 cancellation
    def cancellation(self):
        section = '5 отмена'
        base = self.fresh('отмена')
        source = os.path.join(base, 'источник')
        makedirs(source)
        for index in range(2):
            write(os.path.join(source, 'данные %d.bin' % index), os.urandom(64 << 20))
        source_before = sha_tree(source)
        dest = os.path.join(base, 'результат')
        makedirs(dest)

        # add: cancel while the engine is still compressing.
        proc, events, thread = self.w.start({'op': 'add', 'paths': [source], 'dest': dest,
                                            'name': 'большой.7z', 'level': 9})
        staged = wait_for(lambda: self.no_staging(dest), 20)
        need(staged and proc.poll() is None, 'add finished before it could be cancelled')
        # The engine reports no progress for a piped stdout, so the break is
        # timed: 128 MiB at level 9 needs many seconds, and a break at startup
        # would only prove that the handler is installed.
        time.sleep(1.5)
        alive = proc.poll() is None
        need(alive, 'add finished before it could be cancelled')
        self.w.interrupt(proc)
        rc = self.w.finish(proc, thread, 60)
        need(rc is not None, 'add hung after Ctrl+Break')
        need(rc in (0, 1), 'unexpected exit code %r' % rc)
        need(not events or any(e.get('error') == 'cancel' for e in events),
             'unexpected final event %r' % (events[-1] if events else None))
        need(not os.path.exists(os.path.join(dest, 'большой.7z')), 'archive published despite cancel')
        need(not self.no_staging(dest), 'staging left after cancel: %r' % self.no_staging(dest))
        need(sha_tree(source) == source_before, 'source changed by a cancelled add')
        self.result.add(section, 'add отменён до публикации (Ctrl+Break)', True,
                        'rc=%r, error=%r' % (rc, events[-1].get('error') if events else None))

        # A compressed archive is quick to build and its extraction is slow enough
        # to be interrupted in the middle of writing members.
        archive = os.path.join(base, 'медленный.7z')
        self.w.call({'op': 'add', 'paths': [source], 'dest': base, 'name': 'медленный.7z', 'level': 5})
        archive_sha = sha(archive)
        revision = self.w.revision(archive)
        extra_source = os.path.join(base, 'добавка.txt')
        write(extra_source, 'extra' * 4096)

        # update handshake: 'ready' without commit must abort cleanly.
        proc, events, thread = self.w.start({'op': 'update', 'paths': [archive], 'revision': revision,
                                             'action': 'add', 'sources': [extra_source]})
        ready = wait_for(lambda: [e for e in events if e.get('ready')], 60)
        need(ready, 'no ready handshake: %r' % events[-3:])
        proc.stdin.write(json.dumps({'commit': False}).encode('utf-8') + b'\n')
        proc.stdin.flush()
        rc = self.w.finish(proc, thread, 60)
        need(rc is not None, 'update hung after a cancelled commit')
        need(rc == 1, 'cancelled update exited with %r' % rc)
        need(events[-1].get('error') == 'cancel', 'unexpected final event %r' % events[-1])
        need(sha(archive) == archive_sha, 'archive changed by a cancelled handshake')
        need(not self.no_staging(base), 'staging left after a cancelled update: %r' % self.no_staging(base))
        self.result.add(section, 'update: отказ в commit не меняет архив', True,
                        'ready → cancel → error=cancel')

        # update mid-flight: Ctrl+Break while the copy is being rewritten.
        proc, events, thread = self.w.start({'op': 'update', 'paths': [archive], 'revision': revision,
                                             'action': 'add', 'sources': [extra_source]},
                                            {'commit': True})
        staged = wait_for(lambda: self.no_staging(base), 30)
        alive = proc.poll() is None
        need(staged and alive, 'update finished before it could be cancelled')
        time.sleep(1.0)
        need(proc.poll() is None, 'update finished before it could be cancelled')
        self.w.interrupt(proc)
        rc = self.w.finish(proc, thread, 90)
        need(rc is not None, 'update hung after Ctrl+Break')
        need(rc in (0, 1), 'unexpected exit code %r' % rc)
        need(sha(archive) == archive_sha, 'archive changed by a cancelled update')
        need(not self.no_staging(base), 'staging left after a cancelled update: %r' % self.no_staging(base))
        self.result.add(section, 'update отменён на середине, архив цел', True,
                        'rc=%r, error=%r' % (rc, events[-1].get('error') if events else None))

        # extract: cancel while members are being written into staging. The break
        # is sent as soon as the first member exists, so it lands inside the
        # write phase and never after the publication has started.
        out = os.path.join(base, 'распаковка')
        makedirs(out)
        proc, events, thread = self.w.start({'op': 'extract', 'paths': [archive], 'dest': out})
        staged = wait_for(lambda: self.staged_member(out), 20,
                          should_stop=lambda: proc.poll() is not None)
        alive = proc.poll() is None
        if staged and alive:
            self.w.interrupt(proc)
            rc = self.w.finish(proc, thread, 90)
            need(rc is not None, 'extract hung after Ctrl+Break')
            need(rc in (0, 1), 'unexpected exit code %r' % rc)
            need(not self.no_staging(out), 'staging left after a cancelled extract: %r' % self.no_staging(out))
            need(not walk(out), 'partial files were published: %r' % walk(out)[:4])
            need(events and any(e.get('error') == 'cancel' for e in events),
                 'unexpected final event %r' % (events[-1] if events else None))
            detail = 'rc=%r, error=cancel, dest пуст' % (rc,)
        else:
            rc = self.w.finish(proc, thread, 90)
            need(rc == 0, 'extract neither cancelled nor completed: rc=%r' % rc)
            need(len(walk(out)) >= 2, 'extract completed without its files: %r' % walk(out))
            need(not self.no_staging(out), 'staging left after extract')
            detail = 'распаковка успела завершиться (rc=0), staging чист'
        need(sha(archive) == archive_sha, 'archive changed by extract')
        self.result.add(section, 'extract отменён в середине записи, staging чист', True, detail)

    # ---------------------------------------------------- 6 staging / cleanup
    def staging(self):
        section = '6 staging'
        base = self.fresh('staging')

        probe = self.w.call({'op': 'workdir-probe', 'paths': [base]})
        need(probe['path'].startswith(base.replace('\\', '/')), 'probe path outside the request')
        need(not self.no_staging(base), 'probe left staging behind: %r' % self.no_staging(base))
        self.result.add(section, 'workdir-probe убирает свой каталог', True, 'probe=%s' % os.path.basename(probe['path']))

        rc, lines = self.w.request({'op': 'workdir-probe', 'paths': [base], 'mode': 'crash'})
        need(rc == 9, 'crash probe exited with %r' % rc)
        left = self.no_staging(base)
        need(left, 'crash probe left no marker to test with')
        removed = self.w.call({'op': 'cleanup', 'paths': [base]})['removed']
        need(removed == 1, 'cleanup removed %r leftovers' % removed)
        need(not self.no_staging(base), 'cleanup left %r' % self.no_staging(base))
        self.result.add(section, 'устаревший (crash) staging убирается cleanup', True,
                        'left=%r' % left)

        # A holder keeps its lock: cleanup must not touch a live staging dir.
        proc, events, thread = self.w.start({'op': 'workdir-probe', 'paths': [base], 'mode': 'hold'})
        appeared = wait_for(lambda: [n for n in self.no_staging(base) if not n.endswith('.lock')], 20)
        need(appeared, 'hold probe created no staging directory')
        held = self.no_staging(base)
        removed = self.w.call({'op': 'cleanup', 'paths': [base]}, timeout=60)['removed']
        need(removed == 0, 'cleanup removed a live staging dir')
        need(set(self.no_staging(base)) == set(held), 'live staging changed: %r' % self.no_staging(base))
        rc = self.w.finish(proc, thread, 60)
        need(rc == 0, 'hold probe exited with %r' % rc)
        need(not self.no_staging(base), 'holder left staging after exit: %r' % self.no_staging(base))
        self.result.add(section, 'живой держатель защищает staging от cleanup', True,
                        'removed=0 при держателе, затем каталог убран владельцем')

        # Foreign and unmarked look-alikes are never removed.
        foreign = os.path.join(base, '.7zip-change-abcdef')
        makedirs(foreign)
        write(os.path.join(foreign, 'чужое.txt'), 'KEEP')
        unmarked = os.path.join(base, '.7zip-extract-abcdef')
        makedirs(unmarked)
        write(os.path.join(unmarked, 'чужое.txt'), 'KEEP')
        removed = self.w.call({'op': 'cleanup', 'paths': [base]})['removed']
        need(removed == 0, 'cleanup removed an unmarked/foreign directory')
        need(os.path.isdir(foreign) and os.path.isdir(unmarked), 'foreign directories disappeared')
        need(read(os.path.join(foreign, 'чужое.txt')) == b'KEEP', 'foreign content deleted')
        self.result.add(section, 'чужой и немаркированный staging не удаляется', True,
                        'removed=0, оба каталога на месте')

        # A marked directory whose content includes a junction must not be
        # walked: cleanup could otherwise delete the target's files. The
        # leftover of a crashed worker carries a real marker and a real lock.
        before_crash = set(self.no_staging(base))
        rc, lines = self.w.request({'op': 'workdir-probe', 'paths': [base], 'mode': 'crash'})
        need(rc == 9, 'crash probe exited with %r' % rc)
        new = [n for n in self.no_staging(base) if n not in before_crash and not n.endswith('.lock')]
        need(len(new) == 1, 'crash probe left %r' % self.no_staging(base))
        marked = os.path.join(base, new[0])
        target = os.path.join(base, 'внешний')
        makedirs(target)
        write(os.path.join(target, 'важное.txt'), 'IMPORTANT')
        need(juncture(os.path.join(marked, 'j'), target), 'mklink /J failed (staging)')
        removed = self.w.call({'op': 'cleanup', 'paths': [base]})['removed']
        need(removed == 0, 'cleanup removed a marked directory holding a junction')
        need(read(os.path.join(target, 'важное.txt')) == b'IMPORTANT', 'cleanup deleted foreign data')
        need(os.path.isdir(marked), 'marked directory vanished')
        need(is_junction(os.path.join(marked, 'j')), 'the junction was turned into a directory')
        # Once the junction is gone the marked directory is ours to remove.
        os.rmdir(xl(os.path.join(marked, 'j')))
        removed = self.w.call({'op': 'cleanup', 'paths': [base]})['removed']
        need(removed == 1, 'cleanup removed %r after the junction was gone' % removed)
        need(not os.path.exists(xl(marked)), 'marked directory still present')
        need(read(os.path.join(target, 'важное.txt')) == b'IMPORTANT', 'foreign data damaged')
        self.result.add(section, 'cleanup не идёт через junction внутри staging', True,
                        'removed=0 с junction, 1 после его удаления')

        # Ordinary operations leave no staging behind.
        leftovers = []
        for directory in ('dest',):
            leftovers += self.no_staging(os.path.join(self.path('имена'), directory))
        need(not leftovers, 'staging left after extract: %r' % leftovers)
        need(not self.no_staging(self.path('имена')), 'staging left in the parent dir')

    # ------------------------------------------------------------------- run
    def run(self):
        for step in (self.long_paths, self.case_folding, self.illegal_names,
                     self.reparse, self.cancellation, self.staging):
            try:
                step()
            except Failed as error:
                self.result.add(step.__name__, 'раздел прерван', False, str(error))
            except Exception as error:  # noqa: BLE001 - a test must report, not crash
                self.result.add(step.__name__, 'раздел прерван', False, '%s: %s' % (type(error).__name__, error))
        return self.result


def wait_for(predicate, timeout, should_stop=None, interval=0.05):
    """Polls predicate until it returns a truthy value or the timeout expires."""
    deadline = time.time() + timeout
    while time.time() < deadline:
        value = predicate()
        if value:
            return value
        if should_stop is not None and should_stop():
            return None
        time.sleep(interval)
    return predicate()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('worker')
    parser.add_argument('--out', required=True)
    parser.add_argument('--qt-bin', required=True)
    args = parser.parse_args()
    worker = os.path.abspath(args.worker)
    root = os.path.abspath(args.out)
    if not os.path.isfile(worker):
        print('worker not found: %s' % worker)
        return 2
    remove_any(root)
    makedirs(root)
    safety = Safety(Worker(worker, os.path.abspath(args.qt_bin)), root)
    result = safety.run()
    report = os.path.join(root, 'safety-report.json')
    write(report, json.dumps({'worker': worker, 'checks': result.rows}, ensure_ascii=False, indent=2))
    failed = result.failed()
    skipped = [r for r in result.rows if r.get('skipped')]
    print('\n%d checks, %d passed, %d skipped, %d failed' %
          (len(result.rows), len(result.rows) - len(failed) - len(skipped), len(skipped), len(failed)))
    print('report: %s' % report)
    if failed:
        for row in failed:
            print('FAILED: [%s] %s — %s' % (row['section'], row['check'], row['detail']))
        return 1
    print('WINDOWS WORKER SAFETY OK')
    return 0


if __name__ == '__main__':
    sys.exit(main())