"""X11 drag between a real archive panel and a local directory (isolated Xvfb)."""
from pathlib import Path
import subprocess as sp, tempfile, time, zipfile, os, sys
exe=Path(sys.argv[1]).resolve(); shot=Path.cwd()
with tempfile.TemporaryDirectory(dir=shot) as work:
    root=Path(work);dest=root/'destination';dest.mkdir()
    name='notes.txt';a=root/'project.zip'
    with zipfile.ZipFile(a,'w') as z:z.writestr(name,'inside')
    (dest/'add.txt').write_text('external')
    env=dict(os.environ,HOME=work,XDG_CONFIG_HOME=work,XDG_RUNTIME_DIR=work,XDG_SESSION_TYPE='x11',SEZ7_PATH=str(dest),SEZ7_LANG='ru')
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
            run('import','-window',w,shot/'panels.png')
            x('mousemove',60,158,'click',3);time.sleep(.25)
            run('import','-window','root',shot/'archive-menu.png')
            x('key','Escape');time.sleep(.15)
            x('mousemove',60,158,'click',1,'key','F4');time.sleep(.45)
            editor=x('search','--onlyvisible','--pid',proc.pid).splitlines()[-1]
            assert editor!=w and 'Редактирование' in x('getwindowname',editor)
            x('windowfocus',editor,'key','ctrl+a');x('type','archived');time.sleep(.2)
            run('import','-window',editor,shot/'editor-ru.png')
            x('key','ctrl+s');time.sleep(.8)
            with zipfile.ZipFile(a) as z:assert z.read(name)==b'archived'
            print('F4 Ctrl+S OK')
            def drag(x1,x2,y=158):
                x('windowfocus',w,'mousemove',x1,y,'mousedown',1)
                time.sleep(.15);x('mousemove',x1+25,y+1);time.sleep(.45)
                for i in range(1,11):x('mousemove',x1+(x2-x1)*i//10,y+1+11*i);time.sleep(.04)
                time.sleep(.25);x('mouseup',1);time.sleep(.85)
                run('import','-window','root',shot/'after-drag.png')
            drag(65,770)
            assert (dest/name).read_text()=='archived'
            print('archive -> panel OK')
            drag(565,200)
            with zipfile.ZipFile(a) as z:assert z.read('add.txt')==b'external' and z.read(name)==b'archived'
            assert (dest/'add.txt').read_text()=='external'
            print('panel -> archive OK')
            if '--caja' in sys.argv:
                if 'DBUS_SESSION_BUS_ADDRESS' in env:raise RuntimeError('Run without a shared D-Bus session')
                env.update(GSETTINGS_BACKEND='memory',GIO_USE_VFS='local',XDG_CACHE_HOME=str(root/'cache'),XDG_DATA_HOME=str(root/'data'))
                desktop=root/'Desktop';desktop.mkdir();(desktop/'other.txt').write_text('caja')
                caja=sp.Popen(['dbus-run-session','--','caja','--no-desktop',desktop],env=env,cwd=root,start_new_session=True)
                try:
                    time.sleep(2)
                    cw=x('search','--onlyvisible','--class','Caja').splitlines()[-1]
                    x('windowsize',cw,670,700,'windowmove',cw,605,0,'windowraise',cw);time.sleep(.4)
                    run('import','-window','root',shot/'caja-before.png')
                    drag(52,1000)
                    run('import','-window','root',shot/'caja-after.png')
                    assert (desktop/'add.txt').read_text()=='external'
                    print('archive -> Caja OK')
                    drag(1025,225,141)
                    with zipfile.ZipFile(a) as z:assert z.read('other.txt')==b'caja'
                    assert (desktop/'other.txt').read_text()=='caja'
                    print('Caja -> archive OK')
                finally:
                    import signal
                    if caja.poll() is None:getattr(os,'killpg')(caja.pid,signal.SIGTERM)
                    caja.wait(timeout=6)
                    for target in ('gvfs','doc'):
                        if str(root/target)+' ' in Path('/proc/self/mountinfo').read_text():
                            sp.run(['fusermount3','-uz',str(root/target)],check=True)
        finally:
            proc.terminate();proc.wait(timeout=5)
    finally:
        xvfb.terminate();xvfb.wait(timeout=5)
