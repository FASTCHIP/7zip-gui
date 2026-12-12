"""Optional >2 GiB test. Uses a sparse source, streams verification and checks cancellation."""
import hashlib,json,subprocess,sys,tempfile,shutil,time
from pathlib import Path
exe=Path(sys.argv[1]).resolve()
size=(1<<31)+4097
with tempfile.TemporaryDirectory(dir='.') as tmp:
    root=Path(tmp).resolve();out=root/'out';out.mkdir();src=root/'large.bin';archive=root/'large.zip'
    assert shutil.disk_usage(root).free>size*3
    with src.open('wb') as f:
        f.write(b'first');f.seek(size-4);f.write(b'last')
    def request(op,**extra):
        return json.dumps(dict(op=op,paths=[str(src if op=='add' else archive)],dest=str(root if op=='add' else out),**extra))+'\n'
    def run(op,**extra):
        start=time.monotonic();p=subprocess.run([exe],input=request(op,**extra),capture_output=True,text=True,timeout=140)
        result=json.loads(p.stdout.splitlines()[-1]);assert p.returncode==0 and result.get('done'),result
        print(op,round(time.monotonic()-start,2),flush=True);return result
    run('add',name=archive.name,level=1);assert run('list')['items'][0]['size']==size
    run('test')
    with subprocess.Popen([exe],stdin=subprocess.PIPE,stdout=subprocess.PIPE,text=True) as proc:
        assert proc.stdin and proc.stdout
        proc.stdin.write(request('extract'));proc.stdin.flush()
        for line in proc.stdout:
            event=json.loads(line)
            if 1<=event.get('progress',0)<95:
                assert 0<event['processed']<=event['total'] and event['total']==size,event
                break
        else: raise AssertionError('no progress')
        proc.terminate();data,_=proc.communicate(timeout=20)
        assert json.loads(data.splitlines()[-1])['error']=='cancel' and not list(out.iterdir()),data
    print('cancel cleanup OK',flush=True)
    run('extract')
    def digest(p):
        with p.open('rb') as f: return hashlib.file_digest(f,'sha256').hexdigest()
    assert digest(src)==digest(out/src.name);print('verified',size,digest(src))
