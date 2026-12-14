"""Assemble a clean tagged-by-commit source kit with pinned offline Qt inputs."""
from pathlib import Path
import re, subprocess, sys, tarfile, tempfile
from qt import MODULES, inputs, sha

root=Path(__file__).resolve().parents[1]
folder=root/'third_party/qt'
inputs(folder)
output=Path(sys.argv[1]).resolve();output.parent.mkdir(parents=True,exist_ok=True)
version=re.search(r'project\(7zip-gui VERSION ([0-9.]+)',(root/'CMakeLists.txt').read_text(encoding='utf-8'))
if not version: raise SystemExit('Missing project version')
prefix='7zip-gui-'+version.group(1)+'/'

def git(*args):
    return subprocess.check_output(['git',*args],cwd=root,text=True).strip()

if git('status','--porcelain','--untracked-files=no'):
    raise SystemExit('Commit tracked edits before packaging')
commit=git('rev-parse','HEAD')
def public_metadata(info):
    info.uid=info.gid=0
    info.uname=info.gname='root'
    info.mtime=stamp
    return info

stamp=int(git('show','-s','--format=%ct',commit))
with tempfile.TemporaryDirectory(dir=output.parent) as tmp:
    tar=Path(tmp)/'tree.tar'
    git('archive','--format=tar','--prefix='+prefix,'-o',str(tar),commit)
    with tarfile.open(tar,'a') as package:
        for mod in MODULES:
            name=mod+'.tar.gz'
            package.add(folder/name,arcname=prefix+'third_party/qt/'+name,recursive=False,filter=public_metadata)
    with output.open('xb') as f: subprocess.run(['gzip','-n','-c',tar],check=True,stdout=f)
print(commit,sha(output),output)
