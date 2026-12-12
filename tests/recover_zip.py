"""Structural ZIP recovery: rebuild a lost central directory, never touch the source."""
import hashlib, json, os, struct, subprocess as sp, sys, tempfile, zlib, zipfile
from pathlib import Path
exe=Path(sys.argv[1]).resolve()

def call(path,dest=None,ack=True,expect=None,hook=None,**fields):
    args=dict(op='recover',paths=[str(path)],**fields)
    if dest is not None:args['dest']=dest
    p=sp.Popen([exe],stdin=sp.PIPE,stdout=sp.PIPE,text=True)
    stdin,stdout=p.stdin,p.stdout
    if stdin is None or stdout is None:raise RuntimeError('No pipes')
    def send(value):stdin.write(json.dumps(value)+'\n');stdin.flush()
    send(args)
    staged,event=False,{}
    for line in stdout:
        event=json.loads(line)
        if 'progress' in event:continue
        if event.get('ready'):
            staged=True
            if hook:hook()
            send({'commit':ack});continue
        break
    stdin.close();code=p.wait(timeout=60)
    if expect:
        assert code==1 and event.get('error') in expect.split(),(expect,event,args)
        assert staged==(expect in ('cancel','changed') or hook is not None),('staged',expect,staged)
    else:
        assert code==0 and event.get('done') and staged,(event,args)
    return event

def stamp(path):return hashlib.sha256(Path(path).read_bytes()).hexdigest()
def truncate(path,keep):Path(path).write_bytes(Path(path).read_bytes()[:keep])
def records_only(path):
    with zipfile.ZipFile(path) as z:return z.start_dir

def local(name,data=b'',method=0,flags=0,crc=None,packed=None,size=None,extra=b''):
    raw=name.encode() if isinstance(name,str) else name
    if crc is None:crc=zlib.crc32(data)&0xFFFFFFFF
    if packed is None:packed=len(data)
    if size is None:size=len(data)
    return struct.pack('<IHHHHHIIIHH',0x04034b50,20,flags,method,0,0x21,crc,packed,size,
                       len(raw),len(extra))+raw+extra+data

with tempfile.TemporaryDirectory() as tmp:
    root=Path(tmp);dest=root/'out';dest.mkdir()
    text=('строка '*400).encode()
    members=[('dir/',b''),('dir/отчёт.txt',text),('dir/raw.bin',bytes(range(256))),
             ('empty.txt',b''),('top.txt',b'hello'*200)]
    source=root/'damaged.zip'
    with zipfile.ZipFile(source,'w',zipfile.ZIP_DEFLATED) as z:
        for name,data in members:
            if name.endswith('/'):z.writestr(zipfile.ZipInfo(name),b'')
            elif name.endswith('.bin'):z.writestr(name,data,compress_type=zipfile.ZIP_STORED)
            else:z.writestr(name,data)
    full=stamp(source)
    truncate(source,records_only(source))
    assert stamp(source)!=full
    damaged=stamp(source)
    result=call(source,dest=str(dest),name='fixed.zip')
    assert result['recovered']==len(members),result
    output=Path(result['output'])
    assert output.is_absolute() and output.parent==dest and output.name=='fixed.zip',result
    assert stamp(source)==damaged,'source modified'
    assert output.stat().st_mode & 0o777==0o600
    with zipfile.ZipFile(output) as z:
        assert z.testzip() is None
        assert z.namelist()==[n for n,_ in members]
        for name,data in members:
            if not name.endswith('/'):assert z.read(name)==data,name
    assert not list(dest.glob('.7zip-recover-*'))
    print('RECOVER OK: stored, deflated, UTF-8, empty file and empty directory')
    call(output,dest=str(dest),name='again.zip',expect='format')
    call(source,dest=str(dest),name='cancel.zip',ack=False,expect='cancel')
    assert not (dest/'cancel.zip').exists() and not (dest/'again.zip').exists()
    (dest/'taken.zip').write_bytes(b'keep')
    call(source,dest=str(dest),name='taken.zip',expect='occupied')
    assert (dest/'taken.zip').read_bytes()==b'keep'
    race=dest/'raced.zip'
    call(source,dest=str(dest),name=race.name,expect='occupied',hook=lambda:race.write_bytes(b'other writer'))
    assert race.read_bytes()==b'other writer'
    call(source,dest=str(dest),name='swap.zip',expect='changed',
         hook=lambda:next(dest.glob('.7zip-recover-*/recovered.zip')).write_bytes(b'changed'))
    assert not (dest/'swap.zip').exists()
    print('RECOVER OK: intact archive refused, cancellation and collision')

    bad=root/'crc.zip'
    with zipfile.ZipFile(bad,'w',zipfile.ZIP_STORED) as z:z.writestr('data.bin',b'A'*100)
    with zipfile.ZipFile(bad) as z:info=z.infolist()[0]
    at=info.header_offset+30+len(info.filename)+len(info.extra)
    blob=bytearray(Path(bad).read_bytes());blob[at+40]^=0xFF;Path(bad).write_bytes(bytes(blob))
    truncate(bad,records_only(bad))
    before=stamp(bad)
    call(bad,dest=str(dest),name='crc-out.zip',expect='verify')
    assert stamp(bad)==before and not (dest/'crc-out.zip').exists()
    deflated=root/'deflate.zip'
    with zipfile.ZipFile(deflated,'w',zipfile.ZIP_DEFLATED) as z:z.writestr('data.bin',os.urandom(3000))
    with zipfile.ZipFile(deflated) as z:info=z.infolist()[0]
    at=info.header_offset+30+len(info.filename)+len(info.extra)
    blob=bytearray(Path(deflated).read_bytes());blob[at+info.compress_size//2]^=0x40
    Path(deflated).write_bytes(bytes(blob))
    truncate(deflated,records_only(deflated))
    before=stamp(deflated)
    call(deflated,dest=str(dest),name='deflate-out.zip',expect='verify backend')
    assert stamp(deflated)==before and not (dest/'deflate-out.zip').exists()
    print('RECOVER OK: corrupt member data refused')

    raw=root/'raw.zip'
    raw.write_bytes(local('a',b'kept')+b'unknown'+local('b',b'not lost'))
    call(raw,dest=str(dest),name='raw-out.zip',expect='truncated')
    for name in (b'../escape',b'/abs',b'a/../../b',b'dir\\file',b'./dot',b'C:/bad'):
        raw.write_bytes(local(name,b'x'))
        call(raw,dest=str(dest),name='raw-out.zip',expect='path')
    raw.write_bytes(local(b'a',b'1')+local(b'a',b'2'))
    call(raw,dest=str(dest),name='raw-out.zip',expect='path')
    raw.write_bytes(local(b'caf\x82',b'x'))
    call(raw,dest=str(dest),name='raw-out.zip',expect='path')
    assert not (dest/'raw-out.zip').exists()
    print('RECOVER OK: unsafe, duplicate and non-UTF-8 names refused')

    for what,blob in {'descriptor':local(b'a',b'x',flags=0x08),
                      'encryption':local(b'a',b'x',flags=0x01),
                      'zip64':local(b'a',b'x',packed=0xFFFFFFFF,size=0xFFFFFFFF),
                      'method':local(b'a',b'x',method=12),
                      'directory data':local(b'a/',b'x')}.items():
        raw.write_bytes(blob)
        call(raw,dest=str(dest),name='raw-out.zip',expect='format')
    print('RECOVER OK: descriptor, encryption, zip64, unknown method and directory payload refused')

    whole=root/'whole.zip'
    with zipfile.ZipFile(whole,'w',zipfile.ZIP_DEFLATED) as z:
        z.writestr('a.txt',b'x'*4000);z.writestr('b.txt',b'y'*4000)
    with zipfile.ZipFile(whole) as z:info=z.infolist()[-1]
    at=info.header_offset+30+len(info.filename)+len(info.extra)
    short=root/'short.zip'
    Path(short).write_bytes(Path(whole).read_bytes()[:at+info.compress_size//2])
    call(short,dest=str(dest),name='short-out.zip',expect='truncated')
    Path(short).write_bytes(Path(whole).read_bytes()[:info.header_offset+40])
    call(short,dest=str(dest),name='short-out.zip',expect='truncated')
    print('RECOVER OK: incomplete records refused')

    raw.write_bytes(b''.join(local(b'big%d'%i,b'\0',crc=0,size=0xFFFFFFF0) for i in range(5)))
    call(raw,dest=str(dest),name='limit-out.zip',expect='limit')
    raw.write_bytes(b''.join(local(b'f%d'%i,b'') for i in range(50001)))
    call(raw,dest=str(dest),name='limit-out.zip',expect='limit')
    print('RECOVER OK: payload and record limits')

    os.chmod(source,0o444)
    assert call(source,dest=str(dest),name='readonly.zip')['recovered']==len(members)
    (dest/'readonly.zip').unlink()
    os.chmod(source,0o4644)
    call(source,dest=str(dest),name='setid.zip',expect='readonly')
    os.chmod(source,0o644)
    link=root/'link.zip';link.symlink_to(source)
    call(link,dest=str(dest),name='link.zip',expect='path')
    call(root,dest=str(dest),name='dir.zip',expect='path')
    print('RECOVER OK: read-only source accepted, set-id bits and links refused')

    call(source,dest='relative',name='x.zip',expect='path')
    call(source,dest=str(root/'absent'),name='x.zip',expect='path')
    call(source,name='x.zip',expect='path')
    call(source,dest=str(dest),name='../x.zip',expect='path')
    call(source,dest=str(dest),name='x.txt',expect='path')
    call(source,dest=str(root),name=source.name,expect='occupied')
    print('RECOVER OK: destination and output name validation')

    stale=root/'stale.zip';stale.write_bytes(source.read_bytes())
    call(stale,dest=str(dest),name='stale-out.zip',expect='changed',
         hook=lambda:stale.write_bytes(stale.read_bytes()+b'!'))
    assert not (dest/'stale-out.zip').exists()
    assert not list(dest.glob('.7zip-recover-*'))
    print('RECOVER OK: stale source refused, no staging left behind')
print('RECOVER ZIP OK')