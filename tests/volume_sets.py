"""RC11: automatic, local, disposable numbered 7z/ZIP transactions."""
import base64, hashlib, io, json, os, secrets, subprocess as sp, sys, tempfile, zipfile
from pathlib import Path
worker=Path(sys.argv[1]).resolve(); cli=worker.with_name('7zz')
MiB=1<<20

def digest(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def parts(p):return sorted(p.parent.glob(p.name[:-3]+'[0-9][0-9][0-9]'))
def snap(p):return {x.name:(digest(x),x.stat().st_ino,x.stat().st_ctime_ns) for x in parts(p)}
def run(arc,op='list',*,err='',hook=None,ack=True,**kw):
    p=sp.Popen([worker],stdin=sp.PIPE,stdout=sp.PIPE,text=True)
    inp=p.stdin;out=p.stdout;assert inp and out
    def send(data):inp.write(json.dumps(data)+'\n');inp.flush()
    send(dict(op=op,paths=[str(arc)],**kw));barriers=[];reply={}
    for raw in out:
        event=json.loads(raw)
        if 'progress' in event:continue
        if event.get('ready'):
            barriers.append(event);assert len(barriers)==1
            if hook:hook()
            send({'commit':ack});continue
        reply=event
    rc=p.wait(timeout=12)
    if err:assert rc==1 and reply.get('error') in err.split(),(op,err,reply.get('error'),rc)
    else:assert not rc and reply.get('done'),(op,reply.get('error'),rc)
    assert len(barriers)==int(op=='update' and (not err or bool(hook) or not ack)),(op,err,len(barriers))
    return reply

def content(first):
    with tempfile.TemporaryDirectory() as out:
        sp.run([cli,'x','-bso0','-y','--',first],cwd=out,timeout=25,check=True)
        result={f.relative_to(out).as_posix():f.read_bytes() for f in Path(out).rglob('*') if f.is_file()}
        if first.name.lower().endswith('.zip.001'):
            with zipfile.ZipFile(io.BytesIO(b''.join(p.read_bytes() for p in parts(first)))) as z:
                assert z.testzip() is None
                assert result=={item.filename:z.read(item) for item in z.infolist() if not item.is_dir()}
        return result

with tempfile.TemporaryDirectory() as temp:
    top=Path(temp).resolve()
    for ext in ('7z','zip'):
        root=top/ext;root.mkdir();src=root/'папка';src.mkdir();(src/'empty').mkdir()
        (src/'abc.txt').write_bytes(b'Hello');(src/'keep.bin').write_bytes(os.urandom(2*MiB+123))
        name='Данные.'+ext;first=root/(name+'.001');second=root/(name+'.002')
        sp.run([cli,'a','-mx0','-v1m','-bso0','-t'+ext,'--',name,src.name],cwd=root,check=True)
        listing=run(first);rev=listing['revision'];assert len(parts(first))==3
        backup=second.read_bytes();second.write_bytes(backup)
        run(first,'test',revision=rev,err='changed')
        listing=run(first);rev=listing['revision'];assert listing['summary']['volumeBytes']==MiB and listing['summary']['volumes']==3
        second.rename(root/'hold');run(first,err='sequence');second.symlink_to(root/'hold');run(first,err='path sequence');second.unlink();(root/'hold').rename(second)
        alias=root/(name+'.0002');alias.write_bytes(b'bad');run(first,err='sequence');alias.unlink()
        extra=root/(name+'.005');extra.write_bytes(b'bad');run(first,err='sequence');extra.unlink()
        tail=parts(first)[-1];old=tail.read_bytes();tail.write_bytes(old+b'bad');run(first,'test',err='sequence verify backend');tail.write_bytes(old)
        run(first,'test');rev=run(first)['revision'];print('SET REVISION OK',ext,flush=True)
        if 'revision' in sys.argv:continue
        # A stale tail in the destination is a collision even when only .001 is new.
        residual=root/('next.'+ext+'.005');residual.write_bytes(b'old tail')
        run(src/'abc.txt','add',name='next.'+ext,dest=str(root),volume=1,err='occupied replace')
        assert not (root/('next.'+ext+'.001')).exists() and residual.read_bytes()==b'old tail'
        secret=secrets.token_hex(18);protected='locked.'+ext
        run(src/'keep.bin','add',dest=str(root),name=protected,volume=1,level=0,password=secret)
        locked=root/(protected+'.001');oldset=snap(locked);listed=run(locked,password=secret)
        run(locked,'test',password=secret,revision=listed['revision'])
        assert listed['summary']['encrypted']>0 and listed['summary']['volumes']>=2
        run(locked,'update',action='revolume',setFolder='locked-copy',revision=listed['revision'],err='password readonly backend')
        assert snap(locked)==oldset and not (root/'locked-copy').exists()
        print('PROTECTED READ OK',ext,flush=True)
        original=snap(first);expected=content(first)
        # Never overwrite an existing set, even when the caller supplied a replace policy.
        run(src/'abc.txt','add',name=name,volume=1,policy='replace',dest=str(root),err='occupied replace')
        assert snap(first)==original
        def change(folder,action='edit',*,arc=first,**kw):
            args=dict(revision=run(arc)['revision'],action=action,setFolder=folder)
            if action=='edit':args.update(members=['папка/abc.txt'],body=base64.b64encode(b'Edited').decode())
            args.update(kw);return run(arc,'update',**args)
        result=change('копия');out=root/'копия'/first.name
        assert result['output']==str(out) and result['revision']==run(out)['revision']
        assert snap(first)==original and len(parts(out))==3 and content(first)==expected
        assert content(out)==dict(expected,**{'папка/abc.txt':b'Edited'})
        assert run(out)['summary']['volumeBytes']==MiB
        assert all(p.stat().st_mode & 0o777==0o600 for p in parts(out))
        assert not list((root/'копия').glob('.7zip-*'))
        new=change('resized','revolume',volumeMiB=2);resized=Path(new['output'])
        assert len(parts(resized))==2 and resized.stat().st_size==2*MiB
        assert b''.join(p.read_bytes() for p in parts(first))==b''.join(p.read_bytes() for p in parts(resized))
        for action,args in [('mkdir',dict(name='folder2')),('create',dict(name='added.txt')),('rename',dict(members=['папка/abc.txt'],name='renamed.txt')),('delete',dict(members=['папка/abc.txt'])),('add',dict(sources=[str(src/'abc.txt')]))]:
            reply=change(action,action,**args);current=Path(reply['output']);files=content(current)
            assert files['папка/keep.bin']==expected['папка/keep.bin'] and snap(first)==original
            if action=='delete':assert 'папка/abc.txt' not in files
            if action=='rename':assert files['папка/renamed.txt']==b'Hello'
            if action=='create':assert files['added.txt']==b''
            if action=='add':assert files['abc.txt']==b'Hello'
            if action=='mkdir':assert any(i['path']=='folder2' and i['folder'] for i in run(current)['items'])
        change('cancel',ack=False,err='cancel');change('копия',err='occupied');change('../escape',err='path')
        change(name+'.004',err='path');assert not (root/(name+'.004')).exists()
        change('bad',volumeMiB=-1,err='format limit');change('bad',volumeMiB=True,err='format limit')
        change('bad',chain=['child.zip'],err='readonly');change('bad',mode='sync',err='readonly')
        change('bad',password='not-a-secret',err='readonly');change('bad',limit=10,err='limit')
        change('bad','add',sources=[str(second)],err='special readonly')
        extraDir=root/'toadd';extraDir.mkdir();(extraDir/'file').write_bytes(b'first')
        change('bad','add',sources=[str(extraDir)],err='changed',hook=lambda:(extraDir/'second').write_bytes(b'added-during-commit'))
        workspace=root/'.7zip-session-test';workspace.mkdir(mode=0o700)
        change('bad',workspace=str(root),err='readonly');change('cancel',workspace=str(workspace),ack=False,err='cancel')
        assert not list(workspace.iterdir());workspace.rmdir()
        change('bad','add',sources=[str(root)],err='special path')
        change('race',hook=lambda:(root/'race').mkdir(),err='occupied');assert not list((root/'race').iterdir())
        change('tampered',hook=lambda:next(root.glob('.7zip-volumes-*/ready/*.001')).write_bytes(b'fail'),err='changed')
        change('tampered',hook=lambda:next(root.glob('.7zip-volumes-*/ready')).joinpath('extra').write_bytes(b'unrelated'),err='changed')
        assert snap(first)==original
        change('stale',hook=lambda:second.write_bytes(backup),err='changed')
        run(first,'preview',revision=rev,members=['папка/abc.txt'],err='changed')
        change('appended',hook=lambda:extra.write_bytes(b'new volume'),err='changed sequence');extra.unlink()
        for f in ('cancel','bad','stale','appended','tampered'):assert not (root/f).exists()
        assert content(first)==expected and not list(root.rglob('.7zip-*'))
        print('SET EDIT OK',ext,'all actions, byte-identical re-split, cancellation, races, source retained',flush=True)
