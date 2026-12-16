"""All samples and passwords are synthetic. No command contains password bytes."""
import base64,hashlib,json,os,subprocess as sp,sys,tempfile,secrets
from pathlib import Path
worker=Path(sys.argv[1]).resolve();cli=worker.with_name('7zz')
old='prev-'+secrets.token_hex(8);new='next-'+secrets.token_hex(8)
def invoke(file,op='list',ack=True,fail=False,**fields):
    raw=(json.dumps(dict(paths=[str(file)],op=op,**fields))+'\n'+json.dumps({'commit':ack})+'\n').encode()
    proc=sp.run([worker],input=raw,capture_output=True,timeout=40)
    assert old.encode() not in proc.stdout+proc.stderr and new.encode() not in proc.stdout+proc.stderr
    events=[json.loads(line) for line in proc.stdout.splitlines()];last=events[-1]
    if fail:assert proc.returncode==1 and last.get('error') and not last.get('done'),(op,last.get('error'))
    else:
        assert proc.returncode==0 and last.get('done'),(op,fields.get('action'),last.get('error'))
        if op=='update':assert sum(bool(v.get('ready')) for v in events)==1
    return last

def extract(arc,name,password):
    return sp.run([cli,'x','-so','-ssc','-spd','--',arc,name],input=(password+'\n').encode(),capture_output=True,timeout=20)
with tempfile.TemporaryDirectory() as td:
    root=Path(td);folder=root/'документы';folder.mkdir();(folder/'empty').mkdir()
    (folder/'one.txt').write_bytes(b'abcd');(folder/'keep.txt').write_bytes(b'unchanged')
    for suffix in ('zip','7z'):
        arc=root/('secure.'+suffix);one=folder.name+'/one.txt';keep=folder.name+'/keep.txt'
        invoke(folder,'add',name=arc.name,dest=td,password=old)
        def change(action,secret=old,ack=True,fail=False,**fields):
            before=arc.read_bytes();rev=invoke(arc,password=old)['revision']
            ans=invoke(arc,'update',password=secret,protected=True,action=action,revision=rev,ack=ack,fail=fail,**fields)
            if fail:
                assert arc.read_bytes()==before and invoke(arc,password=old)['revision']==rev
            else:
                assert ans['revision']!=rev
                assert all(x['encrypted'] for x in ans['items'] if not x['folder'] and x['size'])
            return ans
        change('edit',secret='invalid',fail=True,members=[one],body='ZWZnaA==')
        change('edit',ack=False,fail=True,members=[one],body='ZWZnaA==')
        change('edit',members=[one],body='ZWZnaA==')
        assert extract(arc,one,old).stdout==b'efgh' and extract(arc,keep,old).stdout==b'unchanged'
        change('rename',members=[one],name='new.txt');one=folder.name+'/new.txt'
        assert extract(arc,one,old).stdout==b'efgh'
        addition=root/'extra.txt';addition.write_bytes(b'additional')
        change('add',sources=[str(addition)]);assert extract(arc,addition.name,old).stdout==b'additional'
        change('delete',members=[addition.name]);assert addition.name not in {x['path'] for x in invoke(arc,password=old)['items']}
        change('rekey',newPassword='',fail=True);change('rekey',newPassword=new,ack=False,fail=True)
        layout=lambda obj:{(x['path'],x['size'],x['folder']) for x in obj['items']}
        before=layout(invoke(arc,password=old))
        result=change('rekey',newPassword=new)
        assert layout(result)==before
        assert all(x['encrypted'] for x in result['items'] if not x['folder'] and x['size'])
        assert folder.name+'/empty' in {x['path'] for x in result['items']}
        invoke(arc,'test',password=new);invoke(arc,'test',password=old,fail=True)
        if suffix=='7z':invoke(arc,fail=True)
        assert extract(arc,one,new).stdout==b'efgh' and extract(arc,keep,new).stdout==b'unchanged'
        original=arc.read_bytes()
        with sp.Popen([worker],stdin=sp.PIPE,stdout=sp.PIPE,text=True) as child:
            if child.stdin is None or child.stdout is None:raise RuntimeError('No pipes')
            child.stdin.write(json.dumps(dict(op='update',action='rekey',protected=True,password=new,newPassword=old,
                                               paths=[str(arc)],revision=result['revision']))+'\n');child.stdin.flush()
            for line in child.stdout:
                if json.loads(line).get('ready'):break
            else:raise RuntimeError('No commit barrier on password change')
            arc.write_bytes(original+b'external edit')
            tail,_=child.communicate('{"commit":true}\n',timeout=15)
            assert child.returncode==1 and json.loads(tail.splitlines()[-1])['error']=='changed'
            assert arc.read_bytes()==original+b'external edit'
        arc.write_bytes(original)
        assert not list(root.glob('.7zip-*'))
        print('PASSWORD OK',suffix,'edit, rename, add, delete, rekey, cancellation and old password invalidation')
    plain=root/'plain.zip';invoke(folder,'add',name=plain.name,dest=td)
    data=plain.read_bytes();rev=invoke(plain)['revision']
    invoke(plain,'update',action='rekey',revision=rev,password=old,protected=True,newPassword=new,fail=True)
    invoke(plain,'update',action='replace-child',internal=True,replacement=str(addition),members=[one],revision=rev,fail=True)
    assert plain.read_bytes()==data

    for ext in ('7z','zip'):
        d=root/ext;d.mkdir();src=d/'src';src.mkdir()
        pad=os.urandom(1350000);(src/'payload').write_bytes(pad);(src/'note').write_bytes(b'old')
        name='set.'+ext;first=d/(name+'.001');second=d/(name+'.002')
        invoke(src,'add',name=name,dest=str(d),volume=1,level=0,password=old)
        original=[f.read_bytes() for f in (first,second)]
        def update(arc,folder,action='edit',key=old,**extra):
            args=dict(revision=invoke(arc,password=old)['revision'],protected=True,password=key,
                      action=action,setFolder=folder)
            if action=='edit':args.update(members=['src/note'],body=base64.b64encode(b'new').decode())
            args.update(extra);return invoke(arc,'update',**args)
        edited=Path(update(first,'edited')['output'])
        assert extract(edited,'src/note',old).stdout==b'new'
        assert extract(edited,'src/payload',old).stdout==pad
        changed=Path(update(edited,'changed','rekey',newPassword=new)['output'])
        for member,data in [('src/note',b'new'),('src/payload',pad)]:
            assert extract(changed,member,new).stdout==data
            assert extract(changed,member,old).returncode!=0
        if ext=='7z':invoke(changed,fail=True)
        assert invoke(changed,password=new)['summary']['encrypted']>=2
        resized=Path(update(first,'larger','revolume',volumeMiB=2)['output'])
        assert resized.read_bytes()==b''.join(original)
        update(first,'bad',key=new,fail=True);update(first,'bad','revolume',key=new,fail=True)
        update(first,'bad',protected=False,fail=True);update(first,'bad',ack=False,fail=True)
        update(first,'bad','rekey',newPassword=old,fail=True)
        assert not (d/'bad').exists() and not list(d.rglob('.7zip-*'))
        assert original==[f.read_bytes() for f in (first,second)]
        print('PROTECTED SET OK',ext,'edit rekey re-split wrong-key cancel originals')

    # 3. A chain whose layers carry different keys. Reading has to take each
    #    layer's own key; the encrypted flag of the member in its parent says
    #    nothing about the archive that member holds.
    keys=(secrets.token_hex(16),secrets.token_hex(16),secrets.token_hex(16))
    SECRETS=list(keys)
    def read(file,op='list',expect='',**fields):
        raw=(json.dumps(dict(paths=[str(file)],op=op,**fields))+'\n'+json.dumps({'commit':True})+'\n').encode()
        proc=sp.run([worker],input=raw,capture_output=True,timeout=90)
        for key in SECRETS:assert key.encode() not in proc.stdout+proc.stderr,'secret leaked'
        events=[json.loads(line) for line in proc.stdout.splitlines()];last=events[-1]
        if expect:
            assert proc.returncode==1 and last.get('error') in expect.split() and not last.get('done'),(op,last.get('error'))
        else:assert proc.returncode==0 and last.get('done'),(op,last.get('error'))
        return last
    def make(arc,kind,key,files,*extra):
        args=[cli,'a','-t'+kind,'-p','-bso0','-spd',*extra,'--',arc.name]+[f.name for f in files]
        built=sp.run(args,cwd=str(arc.parent),input=(key+'\n').encode(),capture_output=True)
        assert built.returncode==0,(kind,arc.name,built.stderr[-200:])
    for protected_mid in (True,False):
        tag='mid-'+str(protected_mid)
        layer=root/('chain-'+tag);layer.mkdir()
        body=layer/'report.txt';payload=b'chain-body-'+tag.encode();body.write_bytes(payload)
        keep=layer/'keep.bin';keep.write_bytes(b'K'*777)
        inner=layer/'inner.zip';make(inner,'zip',keys[2],[body,keep],'-mem=AES256')
        mid=layer/'mid.7z'
        if protected_mid:make(mid,'7z',keys[1],[inner],'-mhe=on')
        else:
            plain=sp.run([cli,'a','-t7z','-bso0','-spd','--',mid.name,inner.name],cwd=str(layer),capture_output=True)
            assert plain.returncode==0,plain.stderr[-200:]
        outer=layer/'outer.zip';make(outer,'zip',keys[0],[mid],'-mem=AES256')
        chain=['mid.7z','inner.zip'];levels=[keys[0],keys[1] if protected_mid else '',keys[2]]
        pristine=hashlib.sha256(outer.read_bytes()).digest()
        listing=read(outer,chain=chain,passwords=levels)
        assert {x['path'] for x in listing['items']}=={'report.txt','keep.bin'},listing['items']
        assert all(x['encrypted'] for x in listing['items'] if not x['folder'] and x['size'])
        # Entry names need only the keys of the layers that carry the members.
        assert {x['path'] for x in read(outer,chain=chain,passwords=[levels[0],levels[1],''])['items']}==\
            {'report.txt','keep.bin'}
        assert read(outer,'test',chain=chain,passwords=levels)
        assert base64.b64decode(read(outer,'preview',chain=chain,members=['report.txt'],passwords=levels)['preview'])==payload
        found=read(outer,'search',chain=chain,query='chain-body',content=True,passwords=levels)
        assert [x['path'] for x in found['matches']]==['report.txt'],found
        out=root/('out-'+tag);out.mkdir()
        read(outer,'extract',chain=chain,members=['report.txt'],dest=str(out),passwords=levels)
        assert (out/'report.txt').read_bytes()==payload and sorted(p.name for p in out.iterdir())==['report.txt']
        # No key at all never reads the chain: the success above came from the
        # positional keys, not from the encrypted flag of a parent entry.
        read(outer,chain=chain,expect='password')
        read(outer,'preview',chain=chain,members=['report.txt'],expect='password')
        # A key of the neighbouring level never opens the innermost data, and the
        # legacy single password covers only a chain that really shares one key.
        wrong=list(levels);wrong[2]='bad-'+secrets.token_hex(8)
        read(outer,'preview',chain=chain,members=['report.txt'],passwords=wrong,expect='password backend')
        read(outer,'test',chain=chain,passwords=wrong,expect='password backend')
        shifted=[keys[0],levels[1],keys[1]]
        read(outer,'preview',chain=chain,members=['report.txt'],passwords=shifted,expect='password backend')
        read(outer,'preview',chain=chain,members=['report.txt'],password=keys[0],expect='password backend')
        read(outer,'preview',chain=chain,members=['report.txt'],passwords=[levels[0],levels[1],''],expect='password')
        read(outer,'preview',chain=chain,members=['report.txt'],passwords=levels[:2],expect='format')
        read(outer,'preview',chain=chain,members=['report.txt'],passwords=levels,password=keys[0],expect='format')
        assert hashlib.sha256(outer.read_bytes()).digest()==pristine
        assert read(outer,password=keys[0])['items'][0]['path']=='mid.7z'
        assert not list(layer.glob('.7zip-*')) and not list(out.glob('.7zip-*'))
        print('CHAIN READ OK: per-level keys for list/test/preview/extract; protected middle:',protected_mid)

    # 4. A chain whose layers all share one secret still reads with the legacy
    #    single password; the per-level form is additive, never a replacement.
    shared='shared-'+secrets.token_hex(12);SECRETS.append(shared)
    layer=root/'chain-shared';layer.mkdir()
    body=layer/'report.txt';body.write_bytes(b'shared-body')
    def shared_arc(name,kind,files,*extra):
        args=[cli,'a','-t'+kind,'-p','-bso0','-spd',*extra,'--',name]+[f.name for f in files]
        built=sp.run(args,cwd=str(layer),input=(shared+'\n').encode(),capture_output=True)
        assert built.returncode==0,(kind,name,built.stderr[-200:])
    shared_arc('inner.zip','zip',[body],'-mem=AES256')
    shared_arc('mid.7z','7z',[layer/'inner.zip'],'-mhe=on')
    shared_arc('outer.zip','zip',[layer/'mid.7z'],'-mem=AES256')
    outer=layer/'outer.zip';chain=['mid.7z','inner.zip']
    assert {x['path'] for x in read(outer,chain=chain,password=shared)['items']}=={'report.txt'}
    assert base64.b64decode(read(outer,'preview',chain=chain,members=['report.txt'],password=shared)['preview'])==b'shared-body'
    assert {x['path'] for x in read(outer,chain=chain,passwords=[shared]*3)['items']}=={'report.txt'}
    read(outer,chain=chain,password='bad-'+secrets.token_hex(8),expect='password backend')
    print('CHAIN READ OK: the shared password still opens every level')
