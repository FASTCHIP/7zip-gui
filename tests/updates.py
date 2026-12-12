"""Transactional changes must preserve both stale inputs and unrelated content."""
import base64, json, os, subprocess as sp, sys, tempfile, zipfile
from pathlib import Path
exe=Path(sys.argv[1]).resolve(); cli=exe.with_name('7zz')

def call(archive,op='list',ack=True,hook=None,err=None,**args):
    p=sp.Popen([exe],stdin=sp.PIPE,stdout=sp.PIPE,text=True)
    stdin,stdout=p.stdin,p.stdout
    if stdin is None or stdout is None:raise RuntimeError('No pipes')
    def send(obj):stdin.write(json.dumps(obj)+'\n');stdin.flush()
    send(dict(op=op,paths=[str(archive)],**args))
    staged=False
    for line in stdout:
        event=json.loads(line)
        if 'progress' in event:continue
        if event.get('ready'):
            staged=True
            if hook:hook()
            send({'commit':ack});continue
        break
    stdin.close();rc=p.wait(timeout=15)
    if err:
        assert rc==1 and event.get('error') in err.split(), (err,event,args)
    else:
        assert rc==0 and event.get('done') and (op!='update' or staged),(event,args)
    return event

def data(b):return base64.b64encode(b).decode()

def content(a,name):
    return sp.check_output([cli,'x','-so','-ssc','-spd','--',str(a),name],timeout=10)

with tempfile.TemporaryDirectory() as tmp:
    root=Path(tmp); os.chdir(tmp); inp=root/'in';inp.mkdir()
    src=inp/'Тест *.txt';src.write_bytes(b'old!')
    sentinel=inp/'Тест 1.txt';sentinel.write_bytes(b'keep')
    plus=root/'more.txt';plus.write_bytes(b'add')
    for suffix in ('7z','zip'):
        a=root/('demo.'+suffix)
        sp.run([cli,'a','-bso0','-spd','--',str(a),'in'],check=True)
        os.chmod(a,0o640)
        rev=call(a)['revision'];assert rev
        def update(action,err=None,**kwargs):
            global rev
            before=a.read_bytes()
            result=call(a,'update',err=err,revision=rev,action=action,**kwargs)
            if err:
                if 'hook' not in kwargs:assert a.read_bytes()==before
            else:
                rev=call(a)['revision'];assert rev==result['revision'] and a.stat().st_mode & 0o777==0o640
            assert not list(root.glob('.7zip-change-*'))
        member='in/'+src.name
        update('edit',members=[member],body=data(b'new!'))
        assert content(a,member)==b'new!' and content(a,'in/'+sentinel.name)==b'keep'
        assert src.read_bytes()==b'old!'
        update('rename',members=[member],name='новый.txt')
        update('mkdir',name='Папка')
        update('create',prefix='Папка/',name='blank')
        update('add',prefix='Папка/',sources=[str(plus)])
        assert content(a,'Папка/more.txt')==b'add'
        update('add','occupied',prefix='Папка/',sources=[str(plus)])
        extra=root/'bundle';extra.mkdir(exist_ok=True)
        (extra/'empty').mkdir(exist_ok=True);(extra/'doc.txt').write_bytes(b'data')
        update('add',prefix='Папка/',sources=[str(extra)])
        assert content(a,'Папка/bundle/doc.txt')==b'data'
        update('add','changed',sources=[str(plus)],hook=lambda:plus.write_bytes(b'changed'))
        plus.write_bytes(b'add')
        update('add','path special',sources=[str(a)])
        update('mkdir','path',name='../escape')
        update('rename','occupied',members=['in/новый.txt'],name=sentinel.name)
        update('delete','changed',members=['in/новый.txt','absent'])
        update('delete','cancel',members=['in'],ack=False)
        update('rename',members=['Папка'],name='changed')
        update('delete',members=['in/новый.txt','changed/blank'])
        assert content(a,'changed/more.txt')==b'add'
        update('delete',members=['changed'])
        assert content(a,'in/'+sentinel.name)==b'keep'
        if suffix=='zip':
            with zipfile.ZipFile(a) as z:assert z.testzip() is None and z.read('in/'+sentinel.name)==b'keep'
        old=a.read_bytes(); update('mkdir','changed',name='race',hook=lambda:a.write_bytes(b'new file'))
        assert a.read_bytes()==b'new file';a.write_bytes(old)
        update('delete','changed',members=['in'])
        rev=call(a)['revision'];update('delete',members=['in']);assert not call(a)['items']
        print('UPDATE OK',suffix)
    a=root/'locked.zip'
    call(plus,'add',dest=str(root),name=a.name,password='only-for-test')
    call(a,'update',revision=call(a)['revision'],action='mkdir',name='folder',err='readonly')
    target=root/'nested.zip'
    with zipfile.ZipFile(target,'w') as z:z.writestr('folder/a.txt',b'unchanged')
    link=root/'shortcut.zip';link.symlink_to(target)
    call(link,'update',revision=call(target)['revision'],action='mkdir',name='no',err='path readonly changed')
    call(target,'update',revision=call(target)['revision'],action='add',sources=[str(link)],err='special path')
    assert content(target,'folder/a.txt')==b'unchanged'
    call(target,'update',revision=call(target)['revision'],action='rename',members=['folder'],name='dir')
    assert content(target,'dir/a.txt')==b'unchanged'
    call(target,'update',revision=call(target)['revision'],action='rename',members=['dir'],name='folder')
    damaged=root/'damaged.zip'
    damaged.write_bytes(target.read_bytes().replace(b'unchanged',b'corrupted'))
    before=damaged.read_bytes()
    call(damaged,'update',revision=call(damaged)['revision'],action='delete',members=['folder'],err='backend')
    assert damaged.read_bytes()==before
    print('READ-ONLY OK: encryption, symlinks, damaged archive')
    outer=root/'outer.7z'
    other=root/'nested.tar.gz'
    import tarfile
    with tarfile.open(other,'w:gz') as tar:tar.add(target,arcname='sub/inner.zip')
    sp.run([cli,'a','-bso0','--',str(outer),other.name],check=True)
    chain=[other.name,'sub/inner.zip']
    assert call(outer,chain=chain)['items'][0]['path']=='folder/a.txt'
    assert call(outer,'preview',chain=chain,members=['folder/a.txt'])['preview']==data(b'unchanged')
    call(outer,'test',chain=chain)
    call(outer,'extract',chain=chain,dest=tmp,members=['folder/a.txt'])
    assert (root/'folder/a.txt').read_bytes()==b'unchanged'
    call(outer,chain=['not found'],err='changed')
    call(outer,chain=['x']*9,err='limit')
    call(outer,chain=chain,limit=1,err='limit')
    call(outer,'update',chain=chain,action='delete',members=['folder/a.txt'],err='readonly')
    print('NESTED OK: 7z -> tar.gz -> zip, preview, test, extract, limits')
