"""Check a relocated root against its Qt manifest and optional original SDK."""
from pathlib import Path
import hashlib, subprocess as sp, sys
root=Path(sys.argv[1]).resolve()/'usr/libexec/7zip-gui'
sdk=Path(sys.argv[2]).resolve() if len(sys.argv)>2 else None
files={*root.glob('lib/libQt5*.so*'),*root.glob('plugins/**/*.so')}
manifest=(root/'share/7zip-gui/licenses/sources.txt').read_text().splitlines()
records=manifest[manifest.index('SDK SHA256 | staged SHA256 | relative path')+1:]
if not files or len(files)!=len(records):raise RuntimeError('Qt file count mismatch')
covered=set()
for row in records:
    original,digest,rel=row.split()
    path=root/rel
    if path not in files or path.is_symlink():raise RuntimeError(rel)
    if sdk and hashlib.sha256((sdk/rel).read_bytes()).hexdigest()!=original:raise RuntimeError('SDK mismatch: '+rel)
    if hashlib.sha256(path.read_bytes()).hexdigest()!=digest:raise RuntimeError('payload mismatch: '+rel)
    covered.add(path)
if covered!=files:raise RuntimeError('Unlisted Qt file')
for rel in ['platforms/libqxcb.so','platforms/libqwayland-generic.so','platforms/libqoffscreen.so']:
    if root/'plugins'/rel not in covered:raise RuntimeError('Missing '+rel)
for target in [root/'bin/7zip-gui',root/'bin/worker',*files]:
    report=sp.check_output(['ldd',target],env={'LC_ALL':'C','PATH':'/usr/bin:/bin'},text=True)
    if 'not found' in report: raise RuntimeError(report)
    for line in report.splitlines():
        if line.strip().startswith('libQt5') and Path(line.split()[2]).resolve() not in files:
            raise RuntimeError(f'{target}: {line}')
print('QT_PAYLOAD_OK',len(covered),root)
