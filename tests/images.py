"""Independent image generators. Does not mount images or run installer scripts."""
from pathlib import Path
import hashlib, json, os, shutil, subprocess as sp, sys, tempfile
exe=Path(sys.argv[1]).resolve();rpm=Path(sys.argv[2]).resolve()
def cmd(*args):sp.run(args,check=True,stdout=sp.DEVNULL,timeout=60)
def worker(op,src,dst,**opts):
    p=sp.run([exe],input=json.dumps(dict(op=op,paths=[str(src)],dest=str(dst),**opts))+'\n',text=True,capture_output=True,timeout=45)
    if not p.stdout: raise RuntimeError((p.returncode,p.stderr[:100]))
    r=json.loads(p.stdout.splitlines()[-1]);assert r.get('done'),r;return r.get('items',[])
def same(a,b):
    def digest(p):
        with p.open('rb') as f:return hashlib.file_digest(f,'sha256').digest()
    return digest(a)==digest(b)
with tempfile.TemporaryDirectory(dir='.') as tmp:
    root=Path(tmp).resolve();os.chdir(root);src=root/'src';src.mkdir();ref=src/'sample.txt';ref.write_bytes(bytes(range(256))*1024)
    cmd('genisoimage','-quiet','-R','-J','-o','disc.iso',src)
    cmd('genisoimage','-quiet','-udf','-o','disc.udf',src)
    with open('linux.ext4','wb') as f:f.truncate(16<<20)
    cmd('mkfs.ext4','-q','-F','-d',src,'linux.ext4')
    cmd('mkfs.vfat','-C','dos.fat','16384');cmd('mcopy','-i','dos.fat',ref,'::sample.txt')
    disks={'vhd':'vpc','vhdx':'vhdx','vmdk':'vmdk','vdi':'vdi','qcow2':'qcow2'}
    for suffix,fmt in disks.items():
        opts=['-o','force_size=on'] if fmt=='vpc' else []
        cmd('qemu-img','convert','-f','raw','-O',fmt,*opts,'linux.ext4','disk.'+suffix)
    Path('debian-binary').write_text('2.0\n');Path('control').write_text('Package: probe\nVersion: 1.0\nArchitecture: all\nMaintainer: QA <qa@example.org>\nDescription: test\n')
    cmd('tar','-czf','control.tar.gz','control');cmd('tar','-czf','data.tar.gz','-C',src,ref.name);cmd('ar','rc','probe.deb','debian-binary','control.tar.gz','data.tar.gz')
    cmd('msibuild','fixture.msi','-a','Payload',ref)
    bad=[]
    for archive in ['disc.iso','disc.udf','linux.ext4','dos.fat',*['disk.'+x for x in disks],'probe.deb','fixture.msi',rpm]:
        path=Path(archive).resolve(); dest=root/('out-'+path.suffix[1:]);dest.mkdir()
        try:
            items=worker('list',path,dest);assert items
            print(path.suffix,[i['path'] for i in items[:4]],flush=True)
            worker('test',path,dest);worker('extract',path,dest)
            if path.suffix[1:] in disks:
                assert any(same(f,root/'linux.ext4') for f in dest.iterdir() if f.is_file())
                chain=[items[0]['path']]
                assert any(item['path']==ref.name for item in worker('list',path,dest,chain=chain))
                worker('extract',path,dest,chain=chain,members=[ref.name])
                assert same(dest/ref.name,ref)
                print('NESTED EXT4',path.suffix)
            elif path.suffix=='.deb':
                assert same(dest/'data.tar.gz',root/'data.tar.gz');worker('extract',dest/'data.tar.gz',dest);assert same(dest/ref.name,ref)
            elif path.suffix=='.rpm':
                payload=next(f for f in dest.iterdir() if f.is_file());raw=payload.read_bytes();assert path.read_bytes().endswith(raw) and len(raw)>1000
            else:assert any(same(f,ref) for f in dest.rglob('*') if f.is_file())
            print('PASS',path.suffix,flush=True)
        except Exception as e:bad.append((path.suffix,repr(e)))
    assert not bad,bad
