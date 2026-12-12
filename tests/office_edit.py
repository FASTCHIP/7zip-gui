"""Run Writer, Calc or Impress with pyuno under Xvfb. Pass GUI binary and optional extension. Set SEZ7_OFFICE_TEST=private inside the sandbox."""
from pathlib import Path
import subprocess as sp, tempfile, time, zipfile, os, sys, secrets
from xml.etree import ElementTree
exe=Path(sys.argv[1]).resolve(); shot=Path.cwd()
with tempfile.TemporaryDirectory(dir=shot) as work:
    root=Path(work);dest=root/'destination';dest.mkdir()
    if os.environ.get('SEZ7_OFFICE_TEST')!='private':raise RuntimeError('Requires disposable office sandbox')
    ext=sys.argv[2] if len(sys.argv)>2 else 'odt'
    assert ext in ('odt','docx','ods','xlsx','odp','pptx')
    name='sample.'+ext;a=root/'project.zip'
    def contains(doc,value):
        target={'docx':'word/document.xml','xlsx':'xl/sharedStrings.xml','pptx':'ppt/slides/slide1.xml'}.get(ext,'content.xml')
        xml=ElementTree.fromstring(doc.read(target))
        return any(t.strip()==value.decode() for t in xml.itertext())
    env=dict(os.environ,HOME=work,TMPDIR=work,GIO_USE_VFS="local",GSETTINGS_BACKEND="memory",XDG_CACHE_HOME=work,XDG_DATA_HOME=work,XDG_CONFIG_HOME=work,XDG_RUNTIME_DIR=work,XDG_SESSION_TYPE='x11',SEZ7_PATH=str(dest),SEZ7_LANG='ru')
    env.pop('WAYLAND_DISPLAY',None);env.pop('QT_QPA_PLATFORM',None)
    xvfb=sp.Popen([os.environ.get('XVFB','Xvfb'),'-displayfd','1','-screen','0','1280x900x24','-nolisten','tcp'],
        stdout=sp.PIPE,env=dict(env,LD_LIBRARY_PATH=os.environ.get('XVFB_LIB','')),text=True)
    try:
        if xvfb.stdout is None:raise RuntimeError('No display pipe')
        env['DISPLAY']=':'+str(int(xvfb.stdout.readline().strip()))
        def run(*cmd):return sp.check_output(cmd,cwd=root,env=env,timeout=8,text=True).strip()
        def x(*args):return run('xdotool',*map(str,args))
        def wait_for(check,timeout=12):
            end=time.monotonic()+timeout
            while time.monotonic()<end:
                try:
                    value=check()
                    if value:return value
                except (sp.CalledProcessError,IndexError,FileNotFoundError):pass
                time.sleep(.12)
            raise TimeoutError('Window or document not ready')
        def screen():run('import','-window','root',shot/'office-state.png')
        # Private local UNO pipe only, inside the disposable mount/network namespace.
        pipe='pipe,name=rc9'+secrets.token_hex(10)+';urp;StarOffice.ComponentContext'
        office=sp.Popen(['/usr/bin/libreoffice','--nodefault','--nologo','--norestore','--accept='+pipe],cwd=root,env=env)
        script="""
import uno,sys,time
from com.sun.star.beans import PropertyValue
ctx=uno.getComponentContext()
resolver=ctx.ServiceManager.createInstanceWithContext('com.sun.star.bridge.UnoUrlResolver',ctx)
for i in range(60):
    try:
        remote=resolver.resolve('uno:'+sys.argv[1]);break
    except Exception:time.sleep(.12)
else:raise RuntimeError('Private office process not ready')
desktop=remote.ServiceManager.createInstanceWithContext('com.sun.star.frame.Desktop',remote)
file=sys.argv[2];ext=file.rsplit('.',1)[1];action=sys.argv[3]
kind,fmt={'odt':('swriter','writer8'),'docx':('swriter','Office Open XML Text'),
          'ods':('scalc','calc8'),'xlsx':('scalc','Calc MS Excel 2007 XML'),
          'odp':('simpress','impress8'),'pptx':('simpress','Impress MS PowerPoint 2007 XML')}[ext]
def prop(name,value):
    field=PropertyValue();field.Name=name;field.Value=value;return field
if action=='create':
    doc=desktop.loadComponentFromURL('private:factory/'+kind,'_blank',0,(prop('Hidden',True),))
else:
    doc=None
    for i in range(40):
        items=desktop.getComponents().createEnumeration()
        while items.hasMoreElements():
            item=items.nextElement()
            if hasattr(item,'getURL') and uno.fileUrlToSystemPath(item.getURL())==file:
                doc=item;break
        if doc is not None:break
        time.sleep(.15)
    assert doc is not None,'Office model unavailable'
    assert uno.fileUrlToSystemPath(doc.getURL())==file
if action=='close':doc.close(True);sys.exit(0)
if kind=='swriter':target=doc.Text
elif kind=='scalc':target=doc.Sheets.getByIndex(0).getCellByPosition(0,0)
else:
    page=doc.getDrawPages().getByIndex(0)
    if action=='create':
        target=doc.createInstance('com.sun.star.drawing.TextShape');page.add(target)
        size=target.Size;size.Width=14000;size.Height=3000;target.Size=size
    else:target=next(page.getByIndex(i) for i in range(page.getCount()) if getattr(page.getByIndex(i),'String','')=='original')
if action=='create':
    target.String='original'
    doc.storeAsURL(uno.systemPathToFileUrl(file),(prop('FilterName',fmt),));doc.close(True)
else:
    assert target.String=='original',target.String
    target.String='officesavedrc9';doc.store()
    assert not doc.isModified()
"""
        def bridge(path,action):
            env2=dict(env,LD_LIBRARY_PATH='/usr/lib64/libreoffice/program')
            sp.run([sys.executable,'-c',script,pipe,path,action],env=env2,cwd=root,check=True,timeout=20)
        proc=None
        try:
            bridge(root/name,'create')
            with zipfile.ZipFile(root/name) as doc:assert contains(doc,b'original')
            with zipfile.ZipFile(a,'w') as archive:archive.write(root/name,name)
            initial=a.read_bytes()
            proc=sp.Popen([exe,'open',a],cwd=root,env=env)
            time.sleep(.8);w=x('search','--onlyvisible','--pid',proc.pid).splitlines()[-1]
            x('windowmove',w,0,0,'windowfocus',w);time.sleep(.25)
            x('mousemove',60,158,'click',1,'key','ctrl+shift+e');time.sleep(.45)
            dialog=x('search','--onlyvisible','--pid',proc.pid).splitlines()[-1]
            assert dialog!=w,'Missing external editor confirmation'
            x('windowfocus',dialog,'key','Left','Return')
            editor=wait_for(lambda:x('search','--onlyvisible','--name','document.'+ext).splitlines()[-1],18)
            time.sleep(1.2);screen()
            path=next(root.glob('7zip-edit-*/document.'+ext))
            bridge(path,'edit')
            with zipfile.ZipFile(path) as doc:assert contains(doc,b'officesavedrc9')
            assert a.read_bytes()==initial
            edited=path.read_bytes()
            run('import','-window',editor,shot/('office-'+ext+'.png'))
            bridge(path,'close')
            time.sleep(.5)
            update=x('search','--onlyvisible','--pid',proc.pid).splitlines()[-1]
            assert update!=w
            x('windowfocus',update,'key','ctrl+s');wait_for(lambda:a.read_bytes()!=initial)
            import io
            with zipfile.ZipFile(a) as archive,zipfile.ZipFile(io.BytesIO(archive.read(name))) as doc:
                assert contains(doc,b'officesavedrc9') and not contains(doc,b'original')
                assert archive.read(name)==edited
                assert archive.testzip() is None and doc.testzip() is None
            wait_for(lambda:not path.exists())
            print('OFFICE OK:',ext,'inside ZIP, LibreOffice, explicit verified update, private copy removed')
        except Exception:
            screen();raise
        finally:
            if proc is not None:proc.terminate();proc.wait(timeout=6)
            if office.poll() is None:office.terminate();office.wait(timeout=6)
    finally:
        xvfb.terminate();xvfb.wait(timeout=5)
