"""Requires pluma, xdotool, private dbus-run-session and Xvfb."""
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
        proc=sp.Popen([exe,'open',a],cwd=root,env=env)
        try:
            time.sleep(.8);w=x('search','--onlyvisible','--pid',proc.pid).splitlines()[-1]
            x('windowmove',w,0,0,'windowfocus',w);time.sleep(.25)
            x('mousemove',60,158,'click',1,'key','ctrl+shift+e');time.sleep(.45)
            dialog=x('search','--onlyvisible','--pid',proc.pid).splitlines()[-1]
            assert dialog!=w,'Missing external editor confirmation'
            x('windowfocus',dialog,'key','Escape');time.sleep(.15)
            with zipfile.ZipFile(a) as z:assert z.read(name)==b'inside'
            x('windowfocus',w,'key','ctrl+shift+e');time.sleep(.35)
            dialog=x('search','--onlyvisible','--pid',proc.pid).splitlines()[-1]
            x('windowfocus',dialog,'key','Left','Return');time.sleep(1.3)
            editor=x('search','--onlyvisible','--class','Pluma').splitlines()[-1]
            x('windowfocus',editor,'key','ctrl+a');x('type','pluma edited');x('key','ctrl+s');time.sleep(.5)
            with zipfile.ZipFile(a) as z:assert z.read(name)==b'inside'
            x('key','ctrl+q');time.sleep(.45)
            update=x('search','--onlyvisible','--pid',proc.pid).splitlines()[-1]
            run('import','-window',update,shot/'external-ru.png')
            x('windowfocus',update,'key','ctrl+s');time.sleep(1)
            with zipfile.ZipFile(a) as z:assert z.read(name).strip()==b'pluma edited'
            assert not list(root.glob('7zip-edit-*'))
            print('PLUMA: cancel, explicit save, verified ZIP, temporary cleanup OK')
        finally:
            proc.terminate();proc.wait(timeout=5)
    finally:
        xvfb.terminate();xvfb.wait(timeout=5)
