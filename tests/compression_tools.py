"""Only launch the extractor made from the pinned console stub, with inert fixtures."""
from pathlib import Path
import sys,hashlib,os,subprocess as sp,tempfile,json,re,secrets
worker=Path(sys.argv[1]).resolve();cli=worker.with_name('7zz')
which=sys.argv[2:] or ['sfx','hash','bench']
secret=secrets.token_hex(12)
def call(op,paths,err=None,**options):
    data=json.dumps(dict(op=op,paths=list(map(str,paths)),**options))+'\n'+json.dumps({'action':'cancel'})+'\n'
    p=sp.run([worker],input=data,text=True,capture_output=True,timeout=110)
    assert secret not in p.stdout+p.stderr
    events=[json.loads(x) for x in p.stdout.splitlines()];r=events[-1]
    if err:assert p.returncode==1 and r.get('error') in err.split(),(op,err,r.get('error'))
    else:assert not p.returncode and r.get('done'),(op,r.get('error'),p.returncode)
    return r

def digest(p):return hashlib.sha256(p.read_bytes()).hexdigest()
with tempfile.TemporaryDirectory() as tmp:
    root=Path(tmp);src=root/'src';src.mkdir();dest=root/'out';dest.mkdir()
    a=src/'Тест [1].txt';b=src/'two.txt';empty=src/'empty';empty.touch();a.write_bytes(b'abc');b.write_bytes(b'123456789')
    link=root/'link';link.symlink_to(b)
    if 'sfx' in which:
        def add(name,inputs=None,**kw):return call('add',inputs or [a,b],name=name,dest=str(dest),**kw)
        for bad in (True,4,274,1.5,'32'):
            add('bad.7z',fastBytes=bad,err='format')
        add('bad.zip',fastBytes=64,err='format');add('bad.7z',method='PPMd',fastBytes=32,err='format')
        for codec in ('LZMA','LZMA2'):
            for fast in (5,64,273):
                file=codec+str(fast)+'.7z';add(file,method=codec,fastBytes=fast)
                assert sp.check_output([cli,'x','-so','--',dest/file,b.name])==b.read_bytes()
        print('FAST BYTES OK')
        for bad in (True,3,1001,1.5,'32'):
            add('bad.7z',searchCycles=bad,err='format')
        add('bad.zip',searchCycles=64,err='format');add('bad.7z',method='PPMd',searchCycles=32,err='format')
        add('bad.7z',level=0,searchCycles=32,err='format')
        for codec in ('LZMA','LZMA2'):
            for cycles in (4,64,1000):
                file='mc'+codec+str(cycles)+'.7z';add(file,method=codec,searchCycles=cycles)
                assert sp.check_output([cli,'x','-so','--',dest/file,b.name])==b.read_bytes()
                call('test',[dest/file])
        add('mc-auto.7z',method='LZMA2',searchCycles=0)
        for bad in ('BT4','bt1','bt4x',4):
            add('bad.7z',matchFinder=bad,err='format')
        add('bad.zip',matchFinder='bt4',err='format')
        add('bad.7z',method='PPMd',matchFinder='bt4',err='format')
        for codec in ('LZMA','LZMA2'):
            for finder in ('bt2','bt3','bt4','hc4'):
                file='mf'+codec+finder+'.7z';add(file,method=codec,matchFinder=finder,searchCycles=64)
                assert sp.check_output([cli,'x','-so','--',dest/file,b.name])==b.read_bytes()
                call('test',[dest/file])
        add('mf-auto.7z',method='LZMA2',matchFinder='')
        print('SEARCH CYCLES OK')
        print('MATCH FINDER OK')
        for size,blocks in [(0,2),(16,1)]:
            name=str(size)+'.7z';add(name,solidMiB=size)
            values=sp.check_output([cli,'l','-slt','--',dest/name],text=True)
            assert f'Blocks = {blocks}\n' in values,values[-300:]
        for osname,ext,magic,stub,gui in [('linux','run',b'\x7fELF','7zCon-linux.sfx',False),
                                  ('linux-gui','run',b'\x7fELF','7zGui-linux.sfx',True),
                                  ('windows','exe',b'MZ','7zCon-windows.sfx',False)]:
            name='bundle.'+ext if osname=='windows' else ('graphical' if gui else 'console')+'.'+ext
            add(name,sfx=osname,solidMiB=16);archive=dest/name
            raw=archive.read_bytes();prefix=worker.with_name(stub).read_bytes()
            assert raw.startswith(magic) and raw.startswith(prefix) and raw[len(prefix):len(prefix)+6]==bytes.fromhex('377abcaf271c')
            assert bool(archive.stat().st_mode & 0o111)==(osname!='windows')
            assert {v['path'] for v in call('list',[archive])['items']}=={a.name,b.name}
            out=root/osname;out.mkdir()
            if gui:
                done=sp.run([archive,'--extract-to',str(out)],capture_output=True,text=True,timeout=20)
                assert done.returncode==0 and 'SFX_EXTRACT_OK files=2' in done.stdout,(done.returncode,done.stdout,done.stderr)
            else:
                cmd=[archive,'x','-y'] if osname=='linux' else [cli,'x','-t7z','-y','--',archive]
                sp.run(cmd,cwd=out,stdout=sp.DEVNULL,check=True,timeout=10)
            assert (out/a.name).read_bytes()==a.read_bytes() and (out/b.name).read_bytes()==b.read_bytes()
            call('test',[archive]);print('SFX OK',osname,digest(archive))
            if gui:
                # Refusals of the graphical front-end are checked on the created stub.
                blocked=root/'gui-collision';blocked.mkdir();(blocked/a.name).write_bytes(b'keep')
                hit=sp.run([archive,'--extract-to',str(blocked)],capture_output=True,text=True,timeout=20)
                assert hit.returncode==1 and 'SFX_EXTRACT_FAILED exists' in hit.stdout,(hit.returncode,hit.stdout)
                assert sorted(p.name for p in blocked.iterdir())==[a.name] and (blocked/a.name).read_bytes()==b'keep'
                bad=sp.run([archive,'--extract-to','/proc/not-writable/x'],capture_output=True,text=True,timeout=20)
                assert bad.returncode==1 and 'SFX_EXTRACT_FAILED' in bad.stdout,(bad.returncode,bad.stdout)
                unknown=sp.run([archive,'x','-y'],capture_output=True,text=True,timeout=20)
                assert unknown.returncode==3 and 'unknown argument' in unknown.stderr,(unknown.returncode,unknown.stderr)
                assert '7zip-gui SFX' in sp.run([archive,'--version'],capture_output=True,text=True).stdout
                # Encrypted payload: a missing or wrong password is its own refusal,
                # and the right one still extracts the same bytes.
                add('encrypted.run',sfx='linux-gui',password=secret)
                enc=dest/'encrypted.run';pwout=root/'gui-password';pwout.mkdir()
                missing=sp.run([enc,'--extract-to',str(pwout)],capture_output=True,text=True,timeout=20)
                assert missing.returncode==1 and 'SFX_EXTRACT_FAILED password' in missing.stdout,\
                (missing.returncode,missing.stdout,missing.stderr)
                assert not any(pwout.iterdir())
                wrong=sp.run([enc,'--extract-to',str(pwout),'--password-stdin'],input='not-'+secret+'\n',
                capture_output=True,text=True,timeout=20)
                assert wrong.returncode==1 and 'SFX_EXTRACT_FAILED password' in wrong.stdout,\
                (wrong.returncode,wrong.stdout,wrong.stderr)
                assert not any(pwout.iterdir())
                good=sp.run([enc,'--extract-to',str(pwout),'--password-stdin'],input=secret+'\n',
                capture_output=True,text=True,timeout=20)
                assert good.returncode==0 and 'SFX_EXTRACT_OK files=2' in good.stdout,\
                (good.returncode,good.stdout,good.stderr)
                assert (pwout/a.name).read_bytes()==a.read_bytes() and (pwout/b.name).read_bytes()==b.read_bytes()
                assert secret not in missing.stdout+wrong.stdout+good.stdout+missing.stderr+good.stderr
                print('SFX GUI REFUSALS OK: collision, unwritable destination, unknown argument, password')
        invalid=src/'name?.txt';invalid.write_bytes(b'wrong name')
        add('bad.exe',inputs=[invalid],sfx='windows',err='path')
        assert not (dest/'bad.exe').exists()
        protected=dest/'private.run'
        add(protected.name,password=secret,sfx='linux',hideNames=True)
        call('list',[protected],err='password');call('test',[protected],password=secret)
        for hide in (False,True):
            name=str(hide)+'.7z';add(name,password=secret,hideNames=hide)
            if hide:call('list',[dest/name],err='password')
            else:assert call('list',[dest/name])['items'][0]['encrypted']
            call('test',[dest/name],password=secret)
            call('test',[dest/name],password='wrong',err='password backend')
        for name,kw in [('x.run',dict(sfx='linux',volume=1)),('x.exe',dict(sfx='windows',method='BZip2')),
                        ('x.run',dict(sfx='windows')),('x.exe',dict(sfx='other')),('x.7z',dict(solidMiB=True)),
                        ('x.zip',dict(solidMiB=16)),('x.7z',dict(solidMiB=7)),('x.zip',dict(hideNames=True)),
                        ('x.run',dict(sfx='linux',inputs=[link]))]:
            add(name,err='format path special readonly',**kw);assert not (dest/name).exists()
        assert not list(dest.glob('.7zip-*'))
        print('OPTIONS OK: verified Solid blocks, encrypted headers, invalid combinations')
    if 'hash' in which:
        literal=src/'literal *.txt';literal.write_bytes(os.urandom(262147))
        paths=[a,b,empty,literal]
        for algo in ['CRC-32','CRC-64','MD5','SHA-1','SHA-256','SHA-384','SHA-512','SHA3-256','BLAKE2sp','XXH64']:
            res=call('hash',paths,name=algo);rows=res['digests'];assert len(rows)==len(paths) and res['algorithm']==algo
            key=algo if algo=='SHA3-256' else algo.replace('-','')
            for p,row in zip(paths,rows):
                value=sp.check_output([cli,'h','-ba','-scrc'+key,'-spd','--',p],text=True).split()[0].upper()
                assert row==dict(path=str(p),size=p.stat().st_size,digest=value),(algo,row,value)
                if algo.startswith('SHA'):
                    h=hashlib.new('sha3_256' if key=='SHA3-256' else key.lower(),p.read_bytes()).hexdigest()
                    assert h.upper()==value
            print('HASH OK',algo,len(paths))
        call('hash',[a,link],name='SHA-256',err='path special')
        call('hash',[a,src],name='SHA-256',err='path special')
        call('hash',[a],name='unknown',err='format')
        call('hash',[a]*1025,name='CRC-32',err='limit')
    if 'bench' in which:
        for opt in [dict(threads=0),dict(threads=65),dict(dictLog=17),dict(dictLog=28),dict(threads=True),dict(dictLog=20.5)]:
            call('benchmark',[root],err='format limit',**opt)
        for nt in (1,2) if (os.cpu_count() or 1)>1 else (1,):
            res=call('benchmark',[root],threads=nt,dictLog=19)
            raw=res['text'];rows=res['rows'];assert [v['log'] for v in rows]==[18,19]
            assert res['threads']==nt and res['memoryMiB']>0
            for row in rows:
                record=next(line for line in raw.splitlines() if line.strip().startswith(str(row['log'])+':'))
                ints=list(map(int,re.findall(r'\d+',record)))
                assert ints[1:]==row['compress']+row['decompress'] and min(ints)>0
            total=list(map(int,re.findall(r'\d+',next(s for s in raw.splitlines() if s.startswith('Tot:')))))
            assert total[-1]==res['mips'] and total[0]==res['usage']
            print('BENCH OK',nt,'threads:',res['mips'],'MIPS',res['usage'],'% CPU')
