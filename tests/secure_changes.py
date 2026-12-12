"""All samples and passwords are synthetic. No command contains password bytes."""
import base64,json,os,subprocess as sp,sys,tempfile,secrets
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
