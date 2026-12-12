"""Exercise real space pressure in a private tmpfs; no mounted host data is writable."""
from pathlib import Path
import json,subprocess as sp,sys,tempfile,zipfile
worker=Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory(dir=Path.cwd()) as temp:
    root=Path(temp);arc=root/'saved.zip';out=root/'out';out.mkdir()
    with zipfile.ZipFile(arc,'w',zipfile.ZIP_DEFLATED) as z:
        z.writestr('kept.txt','original');z.writestr('repeated',bytes(8<<20))
    original=arc.read_bytes()
    def request(op,**extra):return json.dumps(dict(op=op,paths=[str(arc)],**extra))+'\n'
    def call(op,**extra):
        p=sp.run([worker],input=request(op,**extra),capture_output=True,timeout=10,text=True)
        return json.loads(p.stdout.splitlines()[-1])
    rev=call('list')['revision']
    with sp.Popen([worker],stdin=sp.PIPE,stdout=sp.PIPE,text=True) as proc:
        if proc.stdin is None or proc.stdout is None:raise RuntimeError('No pipes')
        proc.stdin.write(request('update',revision=rev,action='delete',members=['kept.txt']));proc.stdin.flush()
        for line in proc.stdout:
            if json.loads(line).get('ready'):break
        else:raise RuntimeError('No commit barrier')
        proc.kill();assert proc.wait(timeout=5)<0
    assert arc.read_bytes()==original and call('test').get('done')
    remnants=list(root.glob('.7zip-change-*'))
    print('KILLED BEFORE COMMIT: original unchanged, CRC checked, private staging directories:',len(remnants))
    for folder in remnants:assert not folder.stat().st_mode & 0o077
    # Verify both the real tmpfs budget and increased reserve without filling a disk.
    for budget,reserve,ok in [(48,64,False),(96,92,False),(96,64,True)]:
        cmd=['bwrap','--unshare-pid','--unshare-net','--die-with-parent','--ro-bind','/','/','--dev','/dev','--proc','/proc','--tmpfs','/tmp','--size',str(budget<<20),'--tmpfs','/tmp/out','--setenv','TMPDIR','/tmp',str(worker)]
        p=sp.run(cmd,input=request('extract',dest='/tmp/out',reserveMiB=reserve),text=True,capture_output=True,timeout=12)
        assert p.stdout,p.stderr
        result=json.loads(p.stdout.splitlines()[-1]);assert (result.get('done') if ok else result.get('error')=='limit'),result
        print('TMPFS MiB',budget,'reserve MiB',reserve,'extracted' if ok else 'blocked')
    assert call('extract',dest=str(out),limit=4096).get('error')=='limit' and not list(out.iterdir())
    assert call('test',count=1).get('error')=='limit'
    assert arc.read_bytes()==original
    print('Bounded high-ratio payload rejected with no published files')
