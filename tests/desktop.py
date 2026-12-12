"""Exercise relocated release payloads on a disposable X11 or Wayland display.
Run from a private workspace under dbus-run-session. Not a desktop install.
"""
import argparse, os, shutil, subprocess as sp, tempfile, time
from pathlib import Path

parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument('platform',choices=['x11','wayland'])
parser.add_argument('fixture',type=Path,help='tree.7z with folder/sub/Тест 1.txt = hello')
parser.add_argument('executables',nargs='+',type=Path)
args=parser.parse_args()
way=args.platform=='wayland'
with tempfile.TemporaryDirectory(dir=Path.cwd()) as tmp:
    work=Path(tmp)
    env=os.environ.copy()
    for key in ('DISPLAY','WAYLAND_DISPLAY','QT_QPA_PLATFORM','LD_LIBRARY_PATH','QT_PLUGIN_PATH','QT_QPA_PLATFORM_PLUGIN_PATH'):
        env.pop(key,None)
    env.update(GIO_USE_VFS="local",XDG_RUNTIME_DIR=tmp,HOME=tmp,XDG_CONFIG_HOME=tmp,XDG_SESSION_TYPE=args.platform)
    if way:
        env['WAYLAND_DISPLAY']='sez7-test'
        server=['mutter','--headless','--wayland','--no-x11','--virtual-monitor','1280x900','--wayland-display',env['WAYLAND_DISPLAY']]
    else:
        server=[os.environ.get('XVFB','Xvfb'),'-displayfd','1','-screen','0','1280x900x24','-nolisten','tcp']
    server_env=env.copy()
    if not way and 'XVFB_LIB' in os.environ:server_env['LD_LIBRARY_PATH']=os.environ['XVFB_LIB']
    proc=sp.Popen(server,env=server_env,stdout=sp.PIPE,text=True)
    try:
        if way:
            for _ in range(100):
                if (work/env['WAYLAND_DISPLAY']).is_socket(): break
                if proc.poll() is not None: raise RuntimeError('Compositor stopped')
                time.sleep(.1)
            else: raise TimeoutError('No Wayland socket')
        else:
            import select
            if proc.stdout is None: raise RuntimeError("No Xvfb pipe")
            if not select.select([proc.stdout],[],[],10)[0]: raise TimeoutError('Xvfb did not start')
            env['DISPLAY']=':'+str(int(proc.stdout.readline()))
        env['QT_DEBUG_PLUGINS']='1'
        for i,program in enumerate(args.executables):
            folder=work/str(i);folder.mkdir();archive=folder/'tree.7z';shutil.copyfile(args.fixture,archive)
            cmd=[program.resolve()]
            if program.suffix=='.AppImage':cmd.append('--appimage-extract-and-run')
            p=sp.run([*cmd,'extract-here',archive],env=env,cwd=folder,timeout=40,capture_output=True,text=True)
            loaded=[line for line in p.stderr.splitlines() if 'loaded library' in line and 'unloaded' not in line]
            plugin='libqwayland-generic.so' if way else 'libqxcb.so'
            if p.returncode or not any('/plugins/platforms/'+plugin in s for s in loaded):
                raise RuntimeError((p.returncode,loaded,p.stderr[-800:]))
            if any('/usr/lib64/qt5/' in s for s in loaded): raise RuntimeError('Host plugin loaded')
            if (folder/'folder/sub/Тест 1.txt').read_bytes()!=b'hello': raise RuntimeError('Bad result')
            print('PASS',program,args.platform,plugin)
    finally:
        proc.terminate()
        try:proc.wait(8)
        except sp.TimeoutExpired: proc.kill();proc.wait()
