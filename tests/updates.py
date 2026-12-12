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
    print('READ-ONLY OK: encryption, symlinks')
