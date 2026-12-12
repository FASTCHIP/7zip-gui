"""Run only in a private bwrap mount namespace with disposable HOME and /tmp."""
from pathlib import Path
import subprocess as sp, tempfile, time, os, sys
exe=Path(sys.argv[1]).resolve();artifacts=Path.cwd()
if os.environ.get('SEZ7_DISPOSABLE_TEST')!='1' or Path('/tmp').is_symlink():raise RuntimeError('Sandbox required')
with tempfile.TemporaryDirectory(dir='/tmp') as tmp:
    home=Path(tmp);config=home/'config';config.mkdir()
    env=dict(os.environ,HOME=tmp,XDG_CONFIG_HOME=str(config),XDG_CACHE_HOME=tmp+'/cache',XDG_RUNTIME_DIR=tmp,XDG_DATA_HOME=tmp+'/data',XDG_SESSION_TYPE='x11',SEZ7_LANG='ru',LANG='ru_RU.UTF-8',LC_ALL='ru_RU.UTF-8')
    for key in ('WAYLAND_DISPLAY','QT_QPA_PLATFORM','DBUS_SESSION_BUS_ADDRESS','XDG_CURRENT_DESKTOP'):env.pop(key,None)
    xvfb=sp.Popen([env['XVFB'],'-displayfd','1','-screen','0','1280x900x24','-nolisten','tcp'],stdout=sp.PIPE,text=True,env=dict(env,LD_LIBRARY_PATH=env['XVFB_LIB']))
    try:
        if xvfb.stdout is None:raise RuntimeError('No display pipe')
        env['DISPLAY']=':'+str(int(xvfb.stdout.readline().strip()))
        def run(*cmd):return sp.check_output(cmd,cwd=home,env=env,timeout=8,text=True).strip()
        def x(*args):return run('xdotool',*map(str,args))
        def default():return run('gio','mime','application/zip').splitlines()[0].split(': ')[-1]
        mimelist=config/'mimeapps.list';menu=config/'7zip-gui/menu.ini'
        original=b'# untouched\n[Default Applications]\napplication/zip=engrampa.desktop;\ntext/plain=pluma.desktop;\n[Added Associations]\ntext/plain=pluma.desktop;\n'
        mimelist.write_bytes(original);assert default()=='engrampa.desktop',default()
        proc=sp.Popen([exe],cwd=home,env=env)
        try:
            time.sleep(.8);w=x('search','--onlyvisible','--pid',proc.pid).splitlines()[-1]
            def dialog():
                x('windowfocus',w,'key','ctrl+alt+i');time.sleep(.45)
                d=x('search','--onlyvisible','--pid',proc.pid).splitlines()[-1]
                assert d!=w,x('getwindowname',w)
                x('windowmove',d,0,0,'windowfocus',d);time.sleep(.2)
                return d
            d=dialog();run('import','-window',d,artifacts/'context-ru.png')
            x('mousemove',245,26,'click',1);time.sleep(.9)
            run('import','-window',d,artifacts/'associations-ru.png')
            def click_at(px,py):x('mousemove',px,py,'click',1);time.sleep(.12)
            def choose_zip():
                d=dialog();click_at(245,26);time.sleep(.8);click_at(33,179);return d
            click_at(33,179);x('key','Escape');time.sleep(.15)
            assert mimelist.read_bytes()==original and not menu.exists()
            d=dialog();click_at(40,208);click_at(245,26);time.sleep(.8);click_at(33,179);click_at(483,434);time.sleep(.35)
            assert default()=='7zip-gui.desktop', (default(),mimelist.read_bytes())
            assert b'add-zip=false' in menu.read_bytes() and b'add-7z=true' in menu.read_bytes()
            (artifacts/'filtered.ini').write_bytes(menu.read_bytes())
            assert b'text/plain=pluma.desktop;' in mimelist.read_bytes()
            print('ZIP: engrampa -> 7zip-gui; menu ZIP disabled; untouched other keys')
            choose_zip();click_at(483,434);time.sleep(.35)
            assert default()=='engrampa.desktop' and mimelist.read_bytes()==original,mimelist.read_bytes()
            print('ZIP: previous default restored byte for byte')
            d=choose_zip();stale=original+b'# external edit\n';mimelist.write_bytes(stale);click_at(483,434);time.sleep(.25)
            assert mimelist.read_bytes()==stale and default()=='engrampa.desktop'
            print('Concurrent change preserved')
        finally:
            proc.terminate();proc.wait(timeout=6)
    finally:
        xvfb.terminate();xvfb.wait(timeout=6)
