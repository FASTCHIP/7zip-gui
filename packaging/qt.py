"""Fetch only on request; verify all inputs before unpacking or building Qt."""
from pathlib import Path
import argparse, hashlib, shutil, subprocess, tempfile, urllib.request

VERSION='5.15.18'
MODULES={
    'qtbase': ('49adb85d34918034e0d6a4c23817407103fb9f73','965c5a0c1194b6c477471d04c1257d8ade712692e784b4596ea3efdb4954daf2'),
    'qtsvg': ('119bb997151cfcab6b13246b8edd2783ff1df8d5','45dae03c44cf453f45d021b69d92034488e63b6199ef4347160f17ebec25cb84'),
    'qtwayland': ('5a85cd79f9e16f9191d7187aa4b9f34b3f2c969b','4000efdc068bc97d918f832dedf676e5df3e58ef0594488e97769a17b8f4be48')}
FLAGS='-opensource -confirm-license -release -shared -nomake examples -nomake tests -no-opengl -no-feature-vulkan -no-icu -no-cups -no-sql-sqlite -no-pch -no-glib -no-openssl -qt-pcre -qt-harfbuzz -qt-libjpeg -qt-libpng -qt-zlib -fontconfig -xcb -xkbcommon -dbus-runtime'.split()

def sha(path):
    with path.open('rb') as f:
        return hashlib.file_digest(f,'sha256').hexdigest()

def inputs(folder,fetch=False):
    folder.mkdir(exist_ok=True,parents=True)
    for mod,(rev,digest) in MODULES.items():
        path=folder/(mod+'.tar.gz')
        if fetch and not path.exists():
            with tempfile.TemporaryDirectory(dir=folder) as tmp:
                part=Path(tmp)/path.name
                with urllib.request.urlopen(f'https://codeload.github.com/qt/{mod}/tar.gz/{rev}',timeout=180) as response,part.open('wb') as out:
                    shutil.copyfileobj(response,out)
                if sha(part)!=digest: raise SystemExit(f'Unexpected download: {mod}')
                part.replace(path)
        if not path.is_file() or sha(path)!=digest: raise SystemExit(f'Missing or incorrect source: {path}')
        print(mod,rev,digest,flush=True)

def build(folder,work,jobs):
    work.mkdir(parents=True,exist_ok=False)
    prefix=work/'private'
    def run(cwd,*args):
        subprocess.run(args,cwd=cwd,check=True)
    for mod in MODULES:
        src=work/mod
        src.mkdir()
        run(src,'tar','xzf',folder/(mod+'.tar.gz'),'--strip-components=1')
        run(src,work/'qtbase/bin/syncqt.pl','-version',VERSION,'-quiet','.')
    for mod in MODULES:
        directory=work/('build-'+mod[2:]);directory.mkdir()
        if mod=='qtbase': run(directory,work/mod/'configure','-prefix',prefix,*FLAGS)
        else: run(directory,prefix/'bin/qmake',work/mod)
        run(directory,'make',f'-j{jobs}')
        run(directory,'make','install')
    version=subprocess.check_output([prefix/'bin/qmake','-query','QT_VERSION'],text=True).strip()
    if version!=VERSION: raise SystemExit('Qt version mismatch')
    for item in ['lib/libQt5Svg.so.5','plugins/platforms/libqxcb.so','plugins/platforms/libqwayland-generic.so']:
        if not (prefix/item).is_file(): raise SystemExit('Incomplete SDK: '+item)
    print('QT_SDK_OK',prefix)

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('action',choices=['fetch','verify','build'])
    p.add_argument('--sources',type=Path,default=Path(__file__).resolve().parents[1]/'third_party/qt')
    p.add_argument('--work',type=Path,default=Path('qt-build'))
    p.add_argument('-j',type=int,default=4)
    opt=p.parse_args()
    if opt.j<1: p.error('Positive job count required')
    inputs(opt.sources.resolve(),opt.action=='fetch')
    if opt.action=='build': build(opt.sources.resolve(),opt.work.resolve(),opt.j)
