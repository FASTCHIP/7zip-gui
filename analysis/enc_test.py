#!/usr/bin/env python3
# Probe how 7zz decodes archive entry names from different encodings.
import os, struct, subprocess, zlib

D = '/home/hermes/tz-arch'
os.makedirs(D, exist_ok=True)
os.chdir(D)


def stored_zip(path, entries, flag=0):
    """Minimal STORED zip writer with full control over raw name bytes + flag."""
    out = b''
    infos = []
    for name, data in entries:
        crc = struct.pack('<I', zlib.crc32(data) & 0xFFFFFFFF)
        off = len(out)
        out += struct.pack('<IHHHHHIIIHH', 0x04034B50, 20, flag, 0, 0, 0x2821,
                           struct.unpack('<I', crc)[0], len(data), len(data),
                           len(name), 0) + name + data
        infos.append((name, off, crc, len(data)))
    cd = b''
    for name, off, crc, sz in infos:
        cd += struct.pack('<IHHHHHHIIIHHHHHII', 0x02014B50, 20, 20, flag, 0, 0, 0x2821,
                          struct.unpack('<I', crc)[0], sz, sz, len(name), 0, 0, 0, 0, 0, off) + name
    cdoff = len(out)
    out += cd
    out += struct.pack('<IHHHHIIH', 0x06054B50, 0, 0, len(infos), len(infos), len(cd), cdoff, 0)
    open(path, 'wb').write(out)


cases = {
    # name, encoding, utf8-flag
    'utf8.zip':   (['Привет.txt', '中文.txt', '日本語.txt', 'ملф.txt'], 'utf-8', 0x800),
    'cp1251.zip': (['Привет.txt', 'Задание.txt', 'Щука.txt'], 'cp1251', 0),
    'cp866.zip':  (['Привет.txt', 'Щука.txt', 'Ёжик.txt'], 'cp866', 0),
    'cp437.zip':  (['Hello.txt', 'Ünïçödé.txt'], 'cp437', 0),
    'cp1252.zip': (['café.txt', 'Ñandú.txt'], 'cp1252', 0),
    'cp936.zip':  (['中文.txt', '测试文件.txt'], 'gbk', 0),
    'cp932.zip':  (['日本語.txt', 'テスト.txt'], 'cp932', 0),
}

for path, (names, enc, flag) in cases.items():
    stored_zip(path, [(n.encode(enc, 'replace'), b'x') for n in names], flag)
    print('==== %s (enc=%s flag=0x%X) ====' % (path, enc, flag))
    print('  originals: %s' % ' | '.join(names))
    for sw in (['-sccUTF-8'], []):
        r = subprocess.run(['7zz', 'l', '-slt'] + sw + [path], capture_output=True)
        txt = r.stdout.decode('utf-8', 'replace')
        label = ' '.join(sw) if sw else '(no -scc)'
        paths = [l.split(' = ', 1)[1] for l in txt.splitlines() if l.startswith('Path = ')]
        print('  7zz %s -> %s' % (label, ' | '.join(paths) if paths else '<none: %s>' % r.stderr.decode('utf-8','replace').strip()[:80]))

# Also: 7z archive (UTF-16 internal) and tar with UTF-8 names.
print('==== 7z archive (UTF-16 internal) ====')
subprocess.run(['7zz', 'a', '-y', 'test.7z', 'utf8.zip'], capture_output=True)
r = subprocess.run(['7zz', 'l', '-slt', '-sccUTF-8', 'test.7z'], capture_output=True)
print('  ' + ' | '.join(l.split(' = ',1)[1] for l in r.stdout.decode('utf-8','replace').splitlines() if l.startswith('Path = ')))

print('==== tar with UTF-8 names ====')
subprocess.run(['tar', 'cf', 'test.tar', 'Привет.txt', '中文.txt'], capture_output=True)
r = subprocess.run(['7zz', 'l', '-slt', '-sccUTF-8', 'test.tar'], capture_output=True)
print('  ' + ' | '.join(l.split(' = ',1)[1] for l in r.stdout.decode('utf-8','replace').splitlines() if l.startswith('Path = ')))