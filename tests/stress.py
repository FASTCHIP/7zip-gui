"""RC8 resource gates. Use disposable fixtures, never extract the large payload."""
import argparse,hashlib,json,shutil,subprocess as sp,time,zipfile,statistics
from pathlib import Path
pa=argparse.ArgumentParser();pa.add_argument('worker',type=Path);pa.add_argument('--baseline',action='store_true');pa.add_argument('--fixtures',type=Path,required=True)
args=pa.parse_args();worker=args.worker.resolve();cli=worker.with_name('7zz');root=args.fixtures.resolve();root.mkdir(mode=0o700,parents=True,exist_ok=True)
large=root/'over16.zip';many=root/'over50k.zip';bench=root/'bench.zip';size=(16<<30)+4097;count=50001
if args.baseline:
    if list(root.iterdir()):raise RuntimeError('Empty fixture directory required')
    if shutil.disk_usage(root).free<20<<30:raise RuntimeError('Insufficient test space')
    sparse=root/'over16.bin'
    with sparse.open('xb') as f:f.write(b'first');f.seek(size-4);f.write(b'last')
    sp.run([cli,'a','-mx=1','-mmt=2','-bso0','-tzip','--',large,sparse],check=True,timeout=240)
    with zipfile.ZipFile(many,'x') as z:
        for i in range(count):z.writestr('folder/%05d'%i,bytes([i%251]))
    with zipfile.ZipFile(bench,'x',zipfile.ZIP_DEFLATED,compresslevel=1) as z:
        block=bytes(range(256))*4096
        for i in range(32):z.writestr('sample%02d'%i,block*8)
with zipfile.ZipFile(large) as z:assert z.infolist()[0].file_size==size
with zipfile.ZipFile(many) as z:assert len(z.infolist())==count
print('FIXTURES',size,count,hashlib.sha256(bench.read_bytes()).hexdigest(),flush=True)
def check(archive,op='test',error=None,**kw):
    request=dict(op=op,paths=[str(archive)],**kw)
    p=sp.run([worker],input=json.dumps(request)+'\n',text=True,capture_output=True,timeout=145)
    obj=json.loads(p.stdout.splitlines()[-1]);assert obj.get('error')==error and p.returncode==int(error is not None),(obj.get('error'),error,p.returncode)
    if error is None:assert obj['done']
    return obj
check(many,'list','limit');check(large,error='limit');print('DEFAULT LIMITS OK',flush=True)
if not args.baseline:
    rows=check(many,'list',allowEntries=60000)['items'];assert len(rows)==count
    check(many,allowEntries=60000);print('MANY ENTRY TEST OK',len(rows),flush=True)
    check(large,allowGiB=17);print('LARGE STREAM CRC OK',size,flush=True)
    for key,value in [('allowGiB',257),('allowGiB',0),('allowEntries',200001),('allowEntries',-5),('reserveMiB',12),('reserveMiB',4097)]:
        check(bench,error='limit',**{key:value})
    dest=root/'output';dest.mkdir(exist_ok=True)
    check(bench,'extract','limit',dest=str(dest),limit=3000);assert not list(dest.iterdir())
    print('BAD CONFIG AND OUTPUT LIMIT OK',flush=True)
for test in ('worker','7zz'):
    samples=[]
    for i in range(4):
        t=time.perf_counter()
        if test=='worker':check(bench)
        else:sp.run([cli,'t','-mmt=1','-bso0','--',bench],check=True,timeout=30)
        if i:samples.append(round(time.perf_counter()-t,5))
    print(test,samples,'median',statistics.median(samples),flush=True)
