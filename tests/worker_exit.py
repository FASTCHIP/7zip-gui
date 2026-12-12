"""Disposable Xvfb test: loss of a private child during a ZIP update."""
from pathlib import Path
import subprocess as sp, tempfile, time, zipfile, os, sys
exe=Path(sys.argv[1]).resolve(); shot=Path.cwd()
with tempfile.TemporaryDirectory(dir=shot) as work:
    root=Path(work);dest=root/'destination';dest.mkdir()
    name='notes.txt';a=root/'project.zip'
    with zipfile.ZipFile(a,'w') as z:z.writestr(name,'inside')
    (dest/'add.txt').write_text('external')
    env=dict(os.environ,HOME=work,TMPDIR=work,GIO_USE_VFS="local",GSETTINGS_BACKEND="memory",XDG_CACHE_HOME=work,XDG_DATA_HOME=work,XDG_CONFIG_HOME=work,XDG_RUNTIME_DIR=work,XDG_SESSION_TYPE='x11',SEZ7_PATH=str(dest),SEZ7_LANG='ru')
    env.pop('WAYLAND_DISPLAY',None);env.pop('QT_QPA_PLATFORM',None)
    xvfb=sp.Popen([os.environ.get('XVFB','Xvfb'),'-displayfd','1','-screen','0','1280x900x24','-nolisten','tcp'],
        stdout=sp.PIPE,env=dict(env,LD_LIBRARY_PATH=os.environ.get('XVFB_LIB','')),text=True)
    try:
        if xvfb.stdout is None:raise RuntimeError('No display pipe')
        env['DISPLAY']=':'+str(int(xvfb.stdout.readline().strip()))
        def run(*cmd):return sp.check_output(cmd,cwd=root,env=env,timeout=8,text=True).strip()
        def x(*args):return run('xdotool',*map(str,args))
        # Terminate only this test's own worker while its commit is still pending.
        large=root/'large.zip'
        with zipfile.ZipFile(large,'w',zipfile.ZIP_DEFLATED) as z:
            with z.open('one.txt','w') as stream:
                for _ in range(512):stream.write(bytes(1<<20))
        before=large.read_bytes()
        original=root/'.7zip-session-existing';original.mkdir();sentinel=original/'keep';sentinel.write_text('keep')
        proc=sp.Popen([exe,'open',large],cwd=root,env=env)
        try:
            time.sleep(.8);w=x('search','--onlyvisible','--pid',proc.pid).splitlines()[-1]
            x('windowmove',w,0,0,'windowfocus',w);time.sleep(.25)
            x('mousemove',60,158,'click',1,'key','F2');time.sleep(.35)
            dialog=x('search','--onlyvisible','--pid',proc.pid).splitlines()[-1]
            assert dialog!=w
            x('windowfocus',dialog,'key','ctrl+a');x('type','two.txt');x('key','Return')
            end=time.monotonic()+3
            while time.monotonic()<end:
                children=Path(f'/proc/{proc.pid}/task/{proc.pid}/children').read_text().split()
                if list(root.rglob('.7zip-change-*')) and children:break
                time.sleep(.01)
            else:raise RuntimeError('No update worker')
            import signal
            pid=next(int(pid) for pid in children if Path(f'/proc/{pid}/comm').read_text().strip()=='worker')
            os.kill(pid,getattr(signal,'SIGKILL'));time.sleep(.8)
            assert large.read_bytes()==before and sentinel.read_text()=='keep'
            assert not list(root.rglob('.7zip-change-*')), 'Orphaned staging directory'
            assert list(root.glob('.7zip-session-*'))==[original]
            print('Abrupt worker exit: archive and unrelated sentinel intact; GUI cleaned staging')
        finally:
            proc.terminate();proc.wait(timeout=5)
    finally:
        xvfb.terminate();xvfb.wait(timeout=5)
