"""Repeatable local comparison on the same fixtures, not a general speed claim."""
from pathlib import Path
import argparse,subprocess as sp,statistics,time,json,tempfile,hashlib,zipfile
ap=argparse.ArgumentParser();ap.add_argument('old',type=Path);ap.add_argument('new',type=Path);ap.add_argument('fixtures',type=Path);ap.add_argument('--trials',type=int,default=5)
o=ap.parse_args();old=o.old.resolve();new=o.new.resolve();cli=new.with_name('7zz');fixtures=o.fixtures.resolve()
assert old.exists() and new.exists() and cli.exists()
def measure(exe,args,data):
    # A small time(1) parent avoids counting the Python fixture generator's
    # previous high water mark as the smaller child's peak after fork.
    with tempfile.TemporaryDirectory(dir=fixtures) as tmp:
        report=Path(tmp)/'peak'
        start=time.perf_counter()
        p=sp.run(['/usr/bin/time','-o',report,'-f','%M','--',exe,*args],input=(json.dumps(data)+'\n').encode() if data else b'',capture_output=True,timeout=100)
        duration=time.perf_counter()-start
        assert p.returncode==0,(exe,p.stderr[-150:],p.stdout[-150:])
        if data:assert json.loads(p.stdout.splitlines()[-1])['done']
        return duration,int(report.read_text().strip())

def trial(label,funcs):
    elapsed={k:[] for k in funcs};peak={k:[] for k in funcs}
    for i in range(o.trials+1):
        keys=list(funcs);keys=keys[i%len(keys):]+keys[:i%len(keys)]
        for k in keys:
            sec,rss=funcs[k]()
            if i:elapsed[k].append(round(sec,5));peak[k].append(rss)
    for k in funcs:print(json.dumps(dict(case=label,runner=k,seconds=elapsed[k],median_s=statistics.median(elapsed[k]),peak_kib=max(peak[k]))),flush=True)

arc=fixtures/'bench.zip';req={'op':'test','paths':[str(arc)]}
trial('CRC 256 MiB',{ 'RC6':lambda:measure(old,[],req),'candidate':lambda:measure(new,[],req),'7zz':lambda:measure(cli,['t','-mmt=1','-bso0','--',arc],{})})
with tempfile.TemporaryDirectory(dir=fixtures) as tmp:
    root=Path(tmp);many=root/'many.zip'
    with zipfile.ZipFile(many,'w') as z:
        for n in range(40000):z.writestr('records/%05d'%n,b'abc')
    req={'op':'test','paths':[str(many)]}
    trial('CRC 40000 small files',{'RC6':lambda:measure(old,[],req),'candidate':lambda:measure(new,[],req),'7zz':lambda:measure(cli,['t','-mmt=1','-bso0','--',many],{})})
    files=[]
    for i in range(8):
        f=root/('input%d'%i);files.append(f)
        with f.open('wb') as stream:
            for k in range(8):stream.write(hashlib.shake_128(str(i*8+k).encode()).digest(65536)*16)
    def compress(threads):
        package=root/('out%d.7z'%threads)
        result=measure(new,[],dict(op='add',name=package.name,paths=list(map(str,files)),dest=str(root),threads=threads,level=3,dict=4))
        sp.run([cli,'t','-bso0','--',package],check=True,timeout=60)
        package.unlink();return result
    trial('7z 64 MiB verified',{'1 thread':lambda:compress(1),'4 threads':lambda:compress(4)})
