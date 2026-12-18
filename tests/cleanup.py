"""Safe leftover sweep: only marked directories of this user without a live owner."""
from pathlib import Path
import json,os,stat,subprocess as sp,sys,tempfile,time
worker=Path(sys.argv[1]).resolve()
magic=b'z-zip workdir v1\n'
def lockpath(d):return d.with_name(d.name+'.lock')
def marker_body(kind,d):
    st=os.lstat(d)
    return (magic+b'uid='+str(os.geteuid()).encode()+b'\nkind='+kind.encode()+b'\ninode='+
            str(st.st_dev).encode()+b':'+str(st.st_ino).encode()+b'\n')
def make(name,kind='change',body=None,mode=0o700,extra=None):
    d=root/name;os.mkdir(d);os.chmod(d,mode)
    if body is not False:
        fd=os.open(lockpath(d),os.O_CREAT|os.O_EXCL|os.O_WRONLY,0o600)
        os.write(fd,marker_body(kind,d) if body is None else body);os.close(fd)
    if extra:extra(d)
    return d
def run(req,timeout=30):
    p=sp.run([worker],input=json.dumps(dict(req,paths=list(map(str,req['paths']))))+'\n'+json.dumps({'action':'cancel'})+'\n',
             text=True,capture_output=True,timeout=timeout)
    events=[json.loads(x) for x in p.stdout.splitlines() if x.strip()]
    return p.returncode,(events[-1] if events else {}),p.stderr
def cleanup(d):
    rc,r,err=run({'op':'cleanup','paths':[d]});assert rc==0,(rc,err[-400:]);return r['removed']
def probe(d,mode):
    rc,r,err=run({'op':'workdir-probe','paths':[d],'mode':mode});return rc,r,err
def workdirs():
    return [p for p in base.glob('.7zip-*') if p.is_dir() and not p.name.endswith('.lock')]
with tempfile.TemporaryDirectory() as tmp:
    root=Path(tmp);base=root/'base';base.mkdir();outside=root/'outside';outside.mkdir()
    (outside/'keep.txt').write_bytes(b'outside data')
    # A live operation holds the lock and must survive a sweep, then become removable.
    live=sp.Popen([worker],stdin=sp.PIPE,stdout=sp.PIPE,stderr=sp.PIPE,text=True)
    live.stdin.write(json.dumps({'op':'workdir-probe','paths':[str(base)],'mode':'hold'})+'\n');live.stdin.flush()
    held=None
    for _ in range(300):
        found=list(base.glob('.7zip-change-*'));found=[p for p in found if p.is_dir()]
        if found:held=found[0];break
        time.sleep(0.02)
    assert held is not None,'hold probe did not create a directory'
    assert lockpath(held).is_file()
    assert stat.S_IMODE(os.lstat(held).st_mode)==0o700,'staging dir is not private 0700: %o'%stat.S_IMODE(os.lstat(held).st_mode)
    assert stat.S_IMODE(os.lstat(lockpath(held)).st_mode)==0o600,'staging lock is not private 0600: %o'%stat.S_IMODE(os.lstat(lockpath(held)).st_mode)
    assert cleanup(base)==0,'a live operation was swept'
    assert held.is_dir() and lockpath(held).is_file()
    live.kill();live.wait(timeout=10)
    assert cleanup(base)==1,'a released operation was not swept'
    assert not held.exists() and not lockpath(held).exists()
    # An orphan left by an abnormal end: a real lock, no owner process.
    rc,_,err=probe(base,'crash');assert rc==9,(rc,err[-300:])
    orphans=sorted(p for p in base.glob('.7zip-change-*') if p.is_dir());assert len(orphans)==1,orphans
    assert lockpath(orphans[0]).is_file()
    assert cleanup(base)==1 and not orphans[0].exists() and not lockpath(orphans[0]).exists()
    # Foreign and unprovable entries must never be touched.
    plain=base/'.7zip-change-AAAAAA';plain.mkdir();(plain/'own.txt').write_bytes(b'plain')
    wrong_uid=make('.7zip-change-BBBBBB',body=magic+b'uid=99999\nkind=change\ninode=1:1\n')
    unmarked=make('.7zip-recover-CCCCCC',body=False);(unmarked/'x').write_bytes(b'x')
    wrong_kind=make('.7zip-change-DDDDDD',body=magic+b'uid='+str(os.geteuid()).encode()+b'\nkind=layer\ninode=1:1\n')
    public=make('.7zip-change-EEEEEE',mode=0o755)
    mode077=make('.7zip-change-LLLLLL',mode=0o077)
    session=make('.7zip-session-FFFFFF')
    link=base/'.7zip-volumes-GGGGGG';link.symlink_to(outside,target_is_directory=True)
    fileish=base/'.7zip-prep-HHHHHH';fileish.write_bytes(b'not a directory')
    # A replaced path: same name, new inode, the old lock no longer matches.
    replaced=make('.7zip-change-IIIIII');replaced.rename(root/'moved');os.mkdir(replaced);os.chmod(replaced,0o700)
    # A symlink or a special file inside an otherwise valid directory stops the sweep.
    symlinked=make('.7zip-change-JJJJJJ',extra=lambda d:os.symlink(outside/'keep.txt',d/'escape'))
    fifo=make('.7zip-layer-KKKKKK',extra=lambda d:os.mkfifo(d/'pipe'))
    assert cleanup(base)==0,'an unprovable directory was removed'
    assert (outside/'keep.txt').read_bytes()==b'outside data' and link.is_symlink()
    assert (plain/'own.txt').read_bytes()==b'plain'
    for d in (wrong_uid,unmarked,wrong_kind,public,mode077,session,replaced,symlinked,fifo):
        assert d.is_dir(),d
    for d in (wrong_uid,wrong_kind,public,mode077,session,replaced,symlinked,fifo):
        assert lockpath(d).is_file(),d
    assert stat.S_IMODE(os.lstat(mode077).st_mode)==0o077,'mode 0077 fixture changed'
    assert stat.S_IMODE(os.lstat(public).st_mode)==0o755,'mode 0755 fixture changed'
    assert (symlinked/'escape').is_symlink()
    assert stat.S_ISFIFO(os.lstat(fifo/'pipe').st_mode)
    assert fileish.read_bytes()==b'not a directory'
    # Two sweeps at once remove one orphan exactly once.
    rc,_,err=probe(base,'crash');assert rc==9,(rc,err[-300:])
    procs=[sp.Popen([worker],stdin=sp.PIPE,stdout=sp.PIPE,stderr=sp.PIPE,text=True) for _ in range(2)]
    data=json.dumps({'op':'cleanup','paths':[str(base)]})+'\n'+json.dumps({'action':'cancel'})+'\n'
    counts=[]
    for p in procs:
        out=p.communicate(input=data,timeout=30)[0];assert p.returncode==0
        counts.append([json.loads(x)['removed'] for x in out.splitlines() if 'removed' in x][-1])
    assert sorted(counts)==[0,1],counts
    # Argument checks.
    rc,r,err=run({'op':'cleanup','paths':[base,base]});assert rc==1 and r.get('error')=='single'
    rc,r,err=run({'op':'cleanup','paths':[base/'nosuch']});assert rc==1
    rc,r,err=run({'op':'cleanup','paths':[base],'password':'x'});assert rc==1 and r.get('error')=='single'
    print('CLEANUP OK: live owner kept, orphan removed once, foreign/unprovable entries untouched')