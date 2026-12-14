"""Tar archives are compressed from the engine's stream, not from a staged copy.

The sample thread watches the hidden staging directory of a real add job: an
intermediate .tar file would appear there and would double the peak size. The
same fixtures check cancel and byte-exact extraction afterwards.
"""
import hashlib,json,os,random,secrets,subprocess as sp,sys,tempfile,threading,time
from pathlib import Path
worker=Path(sys.argv[1]).resolve();cli=worker.with_name('7zz')

def request(op,paths,**extra):
    return json.dumps(dict(op=op,paths=[str(p) for p in paths],**extra))+'\n'

def invoke(req,timeout=120):
    p=sp.run([worker],input=req,capture_output=True,text=True,timeout=timeout)
    result=json.loads(p.stdout.splitlines()[-1])
    return p.returncode,result

def digest(path):
    with open(path,'rb') as f:return hashlib.sha256(f.read()).hexdigest()

def staged(dest):
    """Regular files currently inside the hidden staging directories."""
    found={}
    for folder in Path(dest).glob('.7zip-*'):
        for path in folder.rglob('*'):
            try:
                if path.is_file() and not path.is_symlink():
                    found[str(path.relative_to(folder))]=path.stat().st_size
            except OSError:
                pass
    return found

with tempfile.TemporaryDirectory() as tmp:
    root=Path(tmp);src=root/'src';src.mkdir();dest=root/'out';dest.mkdir()
    rnd=random.Random(20261214)
    block=bytes(rnd.getrandbits(8) for _ in range(65536))
    # Compressible enough to finish quickly, large enough that the tar stage
    # would be visible for a whole second if it existed.
    for i in range(8):
        with (src/f'f{i}.bin').open('wb') as f:
            for _ in range(64):
                f.write(block);f.write(b'\0'*65536)
    total=sum(p.stat().st_size for p in src.iterdir())
    assert total>48<<20,(total,)

    # 1. A streaming job must never put a .tar file into the staging directory.
    stop=threading.Event();seen={};peak=[0]
    def watch():
        while not stop.is_set():
            current=staged(dest)
            peak[0]=max(peak[0],sum(current.values()))
            for name,size in current.items():
                seen[name]=max(seen.get(name,0),size)
            time.sleep(0.004)
    thread=threading.Thread(target=watch);thread.start()
    try:
        code,result=invoke(request('add',[src],dest=str(dest),name='stream.tar.gz',level=9))
    finally:
        stop.set();thread.join()
    assert code==0 and result.get('done'),result
    archive=dest/'stream.tar.gz';size=archive.stat().st_size
    assert not [name for name in seen if name.endswith('.tar')],sorted(seen)
    # An intermediate archive would push the peak close to size plus tar size.
    assert size>0 and 0<peak[0]<=size+(2<<20),(size,peak[0])
    assert sp.run([cli,'t','-bso0','--',archive]).returncode==0

    # 2. Cancel during the streamed build leaves neither staging nor an archive.
    stop=threading.Event();proc=sp.Popen([worker],stdin=sp.PIPE,stdout=sp.PIPE,text=True)
    assert proc.stdin and proc.stdout
    proc.stdin.write(request('add',[src],dest=str(dest),name='cancelled.tar.gz',level=9))
    proc.stdin.flush()
    seen_progress=False
    for line in proc.stdout:
        event=json.loads(line)
        if event.get('progress') is not None:
            seen_progress=True
            break
    assert seen_progress
    proc.terminate();out,_=proc.communicate(timeout=30)
    final=json.loads(out.splitlines()[-1]) if out.strip() else {}
    assert proc.returncode==1 and final.get('error')=='cancel',(proc.returncode,out[-400:])
    assert not (dest/'cancelled.tar.gz').exists()
    assert not list(dest.glob('.7zip-*')),list(dest.iterdir())

    # 3. Engine codecs and the in-process zstd writer produce readable archives.
    for name,codec in (('a.tar.gz',None),('b.tar.xz',None),('c.tar.bz2',None),('d.tar.zst',None)):
        code,result=invoke(request('add',[src],dest=str(dest),name=name,level=5))
        assert code==0 and result.get('done'),(name,result)
        target=dest/name
        assert target.is_file() and target.stat().st_size>0
        assert sp.run([cli,'t','-bso0','--',target]).returncode==0,name
        out=root/('x-'+name);out.mkdir()
        code,result=invoke(request('extract',[target],dest=str(out)))
        assert code==0 and result.get('done'),(name,result)
        for item in src.iterdir():
            assert digest(item)==digest(out/'src'/item.name),(name,item.name)
    print('TAR STREAM OK: single pass, cancel, gz/xz/bz2/zst byte-exact')