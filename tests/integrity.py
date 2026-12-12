import gzip, json, subprocess, sys, tempfile, zipfile
from pathlib import Path
worker=Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory() as tmp:
    root=Path(tmp); out=root/'out'; out.mkdir()
    def request(path,op='test',**extra):
        return json.dumps(dict(op=op,paths=[str(path)],dest=str(out),**extra))+'\n'
    def reject(path,reason=None,**extra):
        p=subprocess.run([worker],input=request(path,**extra),capture_output=True,text=True,timeout=12)
        result=json.loads(p.stdout.splitlines()[-1]); assert p.returncode==1 and result.get('error'),result
        if reason: assert result['error']==reason,result
    bad=root/'broken.tar.gz'; bad.write_bytes(gzip.compress(b'not a tar file'))
    reject(bad)
    broken=root/'checksum.zip'
    with zipfile.ZipFile(broken,'w',zipfile.ZIP_STORED) as z: z.writestr('file',b'checksum-data')
    broken.write_bytes(broken.read_bytes().replace(b'checksum-data',b'checksum-DATA'))
    reject(broken); reject(broken,op='extract');assert not list(out.iterdir())
    archive=root/'case.zip'
    with zipfile.ZipFile(archive,'w',zipfile.ZIP_DEFLATED) as z: z.writestr('saved',b'a'*10000)
    reject(archive,'limit',limit=9999)
    reject(archive,'changed',op='extract',members=['missing','saved'])
    saved=out/'saved';saved.write_bytes(b'original')
    for change in (archive,saved):
        with subprocess.Popen([worker],stdin=subprocess.PIPE,stdout=subprocess.PIPE,text=True) as p:
            assert p.stdin and p.stdout
            p.stdin.write(request(archive,'extract'));p.stdin.flush()
            for line in p.stdout:
                if 'conflict' in json.loads(line):break
            else: raise AssertionError('missing conflict')
            change.write_bytes(change.read_bytes()+b'!')
            data,_=p.communicate('{"action":"replace"}\n',timeout=10)
            assert p.returncode==1 and json.loads(data.splitlines()[-1])['error']=='changed',data
            assert saved.read_bytes()==(b'original!' if change==saved else b'original')
    assert list(out.iterdir())==[saved]
    print('Nested TAR, test budget, stale selection and two concurrent changes: OK')
    with zipfile.ZipFile(archive,'w') as z:z.writestr('folder/a/b',b'one')
    reject(archive,'limit',count=2)
    with zipfile.ZipFile(archive,'w') as z:z.writestr('folder',b'one');z.writestr('folder/inner',b'other')
    reject(archive,'path')
    for key in ('allowEntries','allowGiB','reserveMiB'):
        for invalid in [0,-1,'bad',True,1.5,999999999]:reject(archive,'limit',**{key:invalid})
    print('Implicit directory budget, file/folder conflict and invalid overrides OK')
