"""Exercise the isolated Qt process group, not just its UI state. Linux/Xvfb only."""
from pathlib import Path
import hashlib, os, select, subprocess as sp, sys, tempfile, time, zipfile

exe=Path(sys.argv[1]).resolve();artifacts=Path.cwd()

def digest(stream):
    obj=hashlib.sha256()
    while chunk:=stream.read(1<<20):obj.update(chunk)
    return obj.digest()

def children(pid):
    p=Path(f'/proc/{pid}/task/{pid}/children')
    return [int(x) for x in p.read_text().split()] if p.exists() else []

def state(pid):
    return Path(f'/proc/{pid}/stat').read_text().split(') ')[1].split()[0]

def until(fn,seconds=8):
    end=time.monotonic()+seconds
    while time.monotonic()<end:
        value=fn()
        if value:return value
        time.sleep(.04)
    raise RuntimeError('Timed out waiting for '+str(fn))

with tempfile.TemporaryDirectory(dir=artifacts) as work:
    root=Path(work)
    env=dict(os.environ,HOME=work,XDG_CONFIG_HOME=work,XDG_RUNTIME_DIR=work,XDG_SESSION_TYPE='x11',SEZ7_LANG='ru')
    for key in ('WAYLAND_DISPLAY','QT_QPA_PLATFORM','DBUS_SESSION_BUS_ADDRESS'):env.pop(key,None)
    server=sp.Popen([os.environ.get('XVFB','Xvfb'),'-displayfd','1','-screen','0','1280x900x24','-nolisten','tcp'],
        env=dict(env,LD_LIBRARY_PATH=os.environ.get('XVFB_LIB','')),stdout=sp.PIPE,text=True)
    try:
        if server.stdout is None or not select.select([server.stdout],[],[],10)[0]:raise RuntimeError('No display pipe')
        env['DISPLAY']=':'+str(int(server.stdout.readline().strip()))
        def x(*args):return sp.run(['xdotool',*map(str,args)],env=env,cwd=root,capture_output=True,timeout=5,text=True).stdout.strip()
        source=root/'payload.bin'
        size=(1<<30)+97
        with source.open('wb') as f:f.write(b'start');f.seek(size-3);f.write(b'end')
        for cancel in (True,False):
            app=sp.Popen([exe,'add-zip',source],cwd=root,env=env)
            group=None
            try:
                window=until(lambda:x('search','--onlyvisible','--pid',app.pid)).splitlines()[-1]
                group=until(lambda:next((p for p in children(app.pid) if Path(f'/proc/{p}/comm').read_text().strip()=='worker'),None))
                child=until(lambda:next(iter(children(group)),None))
                assert group>1 and getattr(os,'getpgid')(group)==group and getattr(os,'getpgid')(child)==group
                x('windowfocus',window);time.sleep(.6);x('key','Pause')
                until(lambda:state(group)=='T' and state(child)=='T',2)
                sp.run(['import','-window',window,artifacts/'paused.png'],env=env,check=True,timeout=5)
                before=Path(f'/proc/{child}/io').read_bytes();time.sleep(.4)
                assert state(group)=='T' and state(child)=='T' and before==Path(f'/proc/{child}/io').read_bytes()
                if cancel:
                    x('key','Escape');assert app.wait(12)!=0
                    assert not (root/'payload.zip').exists() and not list(root.glob('.7zip-*'))
                    print('PAUSE + CANCEL: no archive, no staging residue')
                else:
                    x('key','Pause');until(lambda:state(group)!='T' and state(child)!='T',2)
                    time.sleep(.25);sp.run(['import','-window',window,artifacts/'running.png'],env=env,check=True,timeout=5)
                    assert app.wait(40)==0
                    with zipfile.ZipFile(root/'payload.zip') as archive,archive.open('payload.bin') as unpacked,source.open('rb') as original:
                        assert digest(unpacked)==digest(original)
                    print('PAUSE + RESUME: original SHA-256 verified')
            finally:
                if app.poll() is None:
                    if group and group in children(app.pid) and getattr(os,'getpgid')(group)==group:
                        import signal
                        os.kill(-group,getattr(signal,'SIGCONT'));os.kill(group,signal.SIGTERM)
                    app.terminate();app.wait(5)
    finally:
        server.terminate();server.wait(5)
