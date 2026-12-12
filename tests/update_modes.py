"""Independent checks of verified archive refresh and folder-scoped mirror."""
import tempfile,os,json,subprocess as sp,sys,zipfile
from pathlib import Path
worker=Path(sys.argv[1]).resolve();cli=worker.with_name('7zz')
def update(arc,src,mode,ack=True,fail=False,hook=None,prefix=''):
    rev=sp.run([worker],input=json.dumps(dict(op='list',paths=[str(arc)]))+'\n',text=True,capture_output=True,check=True)
    req=dict(op='update',action='add',paths=[str(arc)],revision=json.loads(rev.stdout.splitlines()[-1])['revision'],prefix=prefix,sources=[str(x) for x in src],mode=mode)
    before=arc.read_bytes();p=sp.Popen([worker],stdin=sp.PIPE,stdout=sp.PIPE,text=True)
    pipe=p.stdin;assert pipe and p.stdout
    def send(obj):pipe.write(json.dumps(obj)+'\n');pipe.flush()
    send(req);barriers=[]
    for line in p.stdout:
        res=json.loads(line)
        if res.get('ready'):
            barriers.append(res);assert arc.read_bytes()==before
            if hook:hook()
            send({'commit':ack})
    rc=p.wait(timeout=15)
    if fail or not ack:
        assert rc==1 and res.get('error') and arc.read_bytes()==before,(mode,rc,res.get('error'))
        if not ack:assert len(barriers)==1 and res['error']=='cancel'
        return
    assert not rc and res.get('done') and len(barriers)==1,(mode,res.get('error'))
    assert not list(arc.parent.glob('.7zip-change-*'))
    return barriers[0]
with tempfile.TemporaryDirectory() as tmp:
    root=Path(tmp);os.chdir(root)
    for suffix in ('zip','7z'):
        folder=root/('team-'+suffix);folder.mkdir();f=folder/'same.txt';g=folder/'newer.txt';lost=folder/'missing';lost.mkdir();(lost/'data').write_bytes(b'unseen')
        sentinel=root/('top-'+suffix);sentinel.write_bytes(b'untouched')
        f.write_bytes(b'keep');g.write_bytes(b'before');ts=1581000000
        os.utime(f,(ts,ts));os.utime(g,(ts,ts))
        arc=root/('target.'+suffix);sp.run([cli,'a','-bso0','--',arc,folder.name,sentinel.name],check=True)
        def contents():
            with tempfile.TemporaryDirectory() as temp:
                sp.run([cli,'x','-bso0','-y','--',arc],cwd=temp,check=True)
                d={x.relative_to(temp).as_posix():x.read_bytes() for x in Path(temp).rglob('*') if x.is_file()}
                assert d[sentinel.name]==b'untouched';return d
        (lost/'data').unlink();lost.rmdir();f.write_bytes(b'diff');os.utime(f,(ts,ts));g.write_bytes(b'after!');os.utime(g,(ts+300,ts+300))
        plus=folder/'плюс.txt';plus.write_bytes(b'added');pref=folder.name+'/'
        update(arc,[folder],'strict',fail=True);update(arc,[folder],'invalid',fail=True)
        update(arc,[folder],'newer',ack=False)
        msg=update(arc,[folder],'newer');d=contents();assert d[pref+'same.txt']==b'keep' and d[pref+'newer.txt']==b'after!' and d[pref+plus.name]==b'added' and d[pref+'missing/data']==b'unseen'
        assert msg['replaced']==1 and msg['removed']==0 and msg['added']==1
        msg=update(arc,[folder],'replace');assert contents()[pref+'same.txt']==b'diff' and msg['removed']==0
        update(arc,[folder],'sync',ack=False)
        update(arc,[folder],'sync',fail=True,hook=lambda:(folder/'race').write_bytes(b'new'))
        update(arc,[sentinel],'sync',fail=True)
        msg=update(arc,[folder],'sync');d=contents();assert pref+'missing/data' not in d and d[pref+'race']==b'new' and msg['removed']>0
        update(arc,[folder],'replace',fail=True,hook=lambda:plus.write_bytes(b'changed before commit'))
        assert contents()[pref+plus.name]==b'added'
        # Identically named folders at other depths are not part of this mirror.
        side=root/('parent-'+suffix);side.mkdir();dup=side/folder.name;dup.mkdir();(dup/'extra').write_bytes(b'old')
        sp.run([cli,'a','-bso0','--',arc,side.name],check=True)
        changed=update(arc,[folder],'sync',prefix=side.name+'/')
        d=contents();assert changed['removed']==1 and side.name+'/'+pref+'extra' not in d
        assert d[pref+plus.name]==b'added' and d[side.name+'/'+pref+plus.name]==b'changed before commit'
        trap=folder/'symlink';trap.symlink_to(sentinel)
        update(arc,[folder],'sync',fail=True);trap.unlink()
        assert contents()==d
        print('MODES OK',suffix,'strict, newer, replace, scoped sync, cancel, race')
