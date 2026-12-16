"""Structural ZIP recovery: rebuild a lost central directory, never touch the source."""
import hashlib, json, mmap, os, shutil, struct, subprocess as sp, sys, tempfile, zlib, zipfile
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

def digest_of(path):
    h=hashlib.sha256()
    with open(path,'rb') as f:
        for chunk in iter(lambda:f.read(1<<20),b''):h.update(chunk)
    return h.hexdigest()

Z32=0xFFFFFFFF
def extra64(blob):
    """The 0x0001 field as a list of 8-byte values, in format order."""
    pos,out=0,None
    while pos+4<=len(blob):
        fid,flen=struct.unpack_from('<HH',blob,pos);pos+=4
        assert pos+flen<=len(blob),'extra field truncated'
        if fid==1:
            assert out is None,'duplicated zip64 field'
            assert flen%8==0,'zip64 field length'
            out=[struct.unpack_from('<Q',blob,pos+i)[0] for i in range(0,flen,8)]
        pos+=flen
    assert pos==len(blob),('extra field length',pos,len(blob))
    return out

def structure(path):
    """Read the rebuilt copy on its own terms.

    The end record, the directory and every local header are parsed with a
    memory map, so member sizes and directory offsets are derived from separate
    fields: a plausible size cannot hide a wrong offset, and the records must
    tile the file from byte zero with no gap, overlap or trailing slack.
    """
    with open(path,'rb') as f:
        size=os.fstat(f.fileno()).st_size
        mm=mmap.mmap(f.fileno(),0,access=mmap.ACCESS_READ)
        try:
            assert size>=22,'copy too small'
            eocd=None
            for at in range(size-22,max(-1,size-22-0xFFFF)-1,-1):
                if mm[at:at+4]==b'PK\x05\x06' and at+22+struct.unpack_from('<H',mm,at+20)[0]==size:
                    eocd=at;break
            assert eocd is not None,'no end record'
            count,cdsize,cdoff=struct.unpack_from('<HII',mm,eocd+10)
            zip64=False
            if eocd>=20 and mm[eocd-20:eocd-16]==b'PK\x06\x07':
                locator=eocd-20
                e64=struct.unpack_from('<Q',mm,locator+8)[0]
                assert struct.unpack_from('<I',mm,locator+16)[0]==1,'locator disks'
                assert mm[e64:e64+4]==b'PK\x06\x06',('no EOCD64 at',e64)
                assert e64+12+struct.unpack_from('<Q',mm,e64+4)[0]==locator,'EOCD64 length'
                assert count==0xFFFF and cdsize==Z32 and cdoff==Z32,('classic end not sentinel',count,cdsize,cdoff)
                count=struct.unpack_from('<Q',mm,e64+32)[0]
                cdsize=struct.unpack_from('<Q',mm,e64+40)[0]
                cdoff=struct.unpack_from('<Q',mm,e64+48)[0]
                assert struct.unpack_from('<Q',mm,e64+24)[0]==count,'EOCD64 counts'
                zip64=True
            pos,seen,entries=cdoff,0,[]
            while pos+46<=cdoff+cdsize:
                assert mm[pos:pos+4]==b'PK\x01\x02',('directory record',pos,mm[pos:pos+4])
                (vmade,vneed,flags,method,time,date,crc,csize,usize,nlen,xlen,clen,
                 dstart,iattr,eattr,off)=struct.unpack_from('<HHHHHHIIIHHHHHII',mm,pos+4)
                name=mm[pos+46:pos+46+nlen]
                blob=mm[pos+46+nlen:pos+46+nlen+xlen]
                assert pos+46+nlen+xlen+clen<=cdoff+cdsize,('record overruns directory',name)
                ex=extra64(blob) or []
                idx=0
                if usize==Z32:usize=ex[idx];idx+=1
                if csize==Z32:csize=ex[idx];idx+=1
                if off==Z32:off=ex[idx];idx+=1
                assert idx==len(ex),('unused zip64 values',name)
                entries.append(dict(name=name,flags=flags,method=method,time=time,date=date,
                                    crc=crc,size=usize,packed=csize,offset=off,version=vneed))
                pos+=46+nlen+xlen+clen;seen+=1
            assert seen==count,('record count',seen,count)
            assert pos==cdoff+cdsize,('directory length',pos,cdoff+cdsize)
            spans=[]
            for e in entries:
                off=e['offset']
                assert mm[off:off+4]==b'PK\x03\x04',('local header',e['name'],off)
                (lver,lflags,method,time,date,crc,lpacked,lsize,lnlen,lxlen)=struct.unpack_from('<HHHHHIIIHH',mm,off+4)
                assert mm[off+30:off+30+lnlen]==e['name'],('local name',e['name'])
                assert (lflags,method,time,date,crc)==(e['flags'],e['method'],e['time'],e['date'],e['crc']),('local fields',e['name'])
                lex=extra64(mm[off+30+lnlen:off+30+lnlen+lxlen]) or []
                idx=0
                if lsize==Z32:lsize=lex[idx];idx+=1
                if lpacked==Z32:lpacked=lex[idx];idx+=1
                assert idx==len(lex),('unused local zip64 values',e['name'])
                assert (lsize,lpacked)==(e['size'],e['packed']),('size mismatch',e['name'],lsize,e['size'],lpacked,e['packed'])
                spans.append((off,off+30+lnlen+lxlen+e['packed']))
            spans.sort()
            assert spans[0][0]==0,('first member offset',spans[0])
            for (a1,b1),(a2,b2) in zip(spans,spans[1:]):assert b1==a2,('gap or overlap',b1,a2)
            assert spans[-1][1]==cdoff,('directory offset',spans[-1][1],cdoff)
            return dict(size=size,zip64=zip64,count=count,entries=entries,directory=(cdoff,cdsize))
        finally:mm.close()

def check_copy(path,names):
    info=structure(path)
    got=[e['name'] for e in info['entries']]
    assert got==[n.encode() if isinstance(n,str) else n for n in names],got
    return info

def local(name,data=b'',method=0,flags=0,crc=None,packed=None,size=None,extra=b''):
    raw=name.encode() if isinstance(name,str) else name
    if crc is None:crc=zlib.crc32(data)&0xFFFFFFFF
    if packed is None:packed=len(data)
    if size is None:size=len(data)
    return struct.pack('<IHHHHHIIIHH',0x04034b50,20,flags,method,0,0x21,crc,packed,size,
                       len(raw),len(extra))+raw+extra+data

def local64(name,data=b'',method=0,crc=None,zsize=True,zpacked=True,extra=None,
            packed=None,size=None):
    """Local record that may store its sizes in the zip64 extra field."""
    raw=name.encode() if isinstance(name,str) else name
    if crc is None:crc=zlib.crc32(data)&0xFFFFFFFF
    pk=len(data) if packed is None else packed
    sz=len(data) if size is None else size
    if extra is None:
        body=(struct.pack('<Q',sz) if zsize else b'')+(struct.pack('<Q',pk) if zpacked else b'')
        extra=b'\x01\x00'+struct.pack('<H',len(body))+body if body else b''
    return struct.pack('<IHHHHHIIIHH',0x04034b50,45,0,method,0,0x21,crc,
                       0xFFFFFFFF if zpacked else pk,0xFFFFFFFF if zsize else sz,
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
    info=check_copy(output,[n for n,_ in members])
    assert not info['zip64'] and info['count']==len(members),info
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

    # A local record may keep its sizes in the zip64 extra field (0x0001) while the
    # header carries the 32-bit sentinel. The rebuilt directory stays ZIP32, so this
    # is a layout change only and the payload must still fit 4 GiB-256.
    z64=root/'local64.zip'
    deflate=zlib.compressobj(6,zlib.DEFLATED,-15)
    payload=deflate.compress(text)+deflate.flush()
    z64.write_bytes(local64(b'big.txt',payload,method=8,crc=zlib.crc32(text),size=len(text))+
                    local64(b'raw.bin',bytes(range(256)))+
                    local64(b'part.bin',b'partial',zsize=False))
    result=call(z64,dest=str(dest),name='z64-out.zip')
    assert result['recovered']==3,result
    with zipfile.ZipFile(dest/'z64-out.zip') as z:
        assert z.testzip() is None
        assert z.namelist()==['big.txt','raw.bin','part.bin']
        assert z.read('big.txt')==text and z.read('raw.bin')==bytes(range(256))
        assert z.read('part.bin')==b'partial'
        assert all(i.compress_size<0xFFFFFFFF and i.file_size<0xFFFFFFFF for i in z.infolist())
    blob=(dest/'z64-out.zip').read_bytes()
    head=struct.unpack_from('<IHHHHHIIIHH',blob,0)
    assert head[1]==45 and head[7]==head[8]==0xFFFFFFFF and head[10]==20,head
    eocd=len(blob)-22
    assert blob[eocd:eocd+4]==b'PK\x05\x06'
    assert struct.unpack_from('<HH',blob,eocd+8)==(0xFFFF,0xFFFF)
    at=struct.unpack_from('<Q',blob,eocd-20+8)[0]
    assert blob[at:at+4]==b'PK\x06\x06',at
    assert struct.unpack_from('<QQ',blob,at+24)==(3,3)
    info=check_copy(dest/'z64-out.zip',['big.txt','raw.bin','part.bin'])
    assert info['zip64'] and info['directory'][0]+info['directory'][1]==at,('directory',info['directory'],at)
    assert [e['size'] for e in info['entries']]==[len(text),256,7],info['entries']
    assert [e['packed'] for e in info['entries']]==[len(payload),256,7],info['entries']
    call(dest/'z64-out.zip',dest=str(dest),name='z64-again.zip',expect='format')
    print('RECOVER OK: zip64 sizes kept, directory rebuilt with an EOCD64 tail')

    pair=b'\x01\x00\x10\x00'+struct.pack('<QQ',1,1)
    big=0xFFFFFFFF+1
    for what,blob in {'duplicated zip64 field':local64(b'a',b'x',extra=pair+pair),
                      'padded zip64 field':local64(b'a',b'x',extra=b'\x01\x00\x0c\x00'+b'\0'*12),
                      'truncated zip64 field':local64(b'a',b'x',extra=b'\x01\x00\x10\x00'+b'\0'*8),
                      'zip64 extra absent':local(b'a',b'x',packed=0xFFFFFFFF,size=0xFFFFFFFF)}.items():
        raw.write_bytes(blob)
        call(raw,dest=str(dest),name='bad64-out.zip',expect='format')
    # Zip64 sizes may not exceed the bytes actually present: that is a truncated
    # source, never a guess. (A value beyond the 32-bit slot needs real 4 GiB data
    # to reach the directory limit guard, so it is not built here.)
    raw.write_bytes(local64(b'a',b'x',packed=big,size=big))
    call(raw,dest=str(dest),name='bad64-out.zip',expect='truncated')
    assert not (dest/'bad64-out.zip').exists()
    print('RECOVER OK: broken or oversized zip64 size fields refused')

    record=local(b'a.txt',b'hello')
    entry=struct.pack('<IHHHHHHIIIHHHHHII',0x02014b50,45,45,0,0,0,0x21,zlib.crc32(b'hello'),5,5,5,
                      0,0,0,0,0,0)+b'a.txt'
    where=len(record)+len(entry)
    intact=(record+entry+
            struct.pack('<IQHHIIQQQQ',0x06064b50,44,45,45,0,0,1,1,len(entry),len(record))+
            struct.pack('<IIQI',0x07064b50,0,where,1)+
            struct.pack('<IHHHHIIH',0x06054b50,0,0,0xFFFF,0xFFFF,0xFFFFFFFF,0xFFFFFFFF,0))
    (root/'intact64.zip').write_bytes(intact)
    with zipfile.ZipFile(root/'intact64.zip') as z:assert z.namelist()==['a.txt']
    call(root/'intact64.zip',dest=str(dest),name='intact64-out.zip',expect='format')
    assert not (dest/'intact64-out.zip').exists()
    print('RECOVER OK: intact archive with a ZIP64 tail refused')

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

    # A real 4 GiB source, not a sparse file: a stored member above the 32-bit
    # size slot needs zip64 sizes in its own header, and the record that follows
    # it needs a zip64 directory offset. Both halves of the layout therefore
    # travel through actual bytes. RECOVER_BIG=1 turns this run on; it needs about
    # three times the member size free and is kept out of the default suite.
    if os.environ.get('RECOVER_BIG')!='1':
        print('RECOVER LARGE: not requested (set RECOVER_BIG=1 for the 4 GiB copy)')
    else:
        with tempfile.TemporaryDirectory() as bigtmp:
            bigroot=Path(bigtmp)
            member=4*(1<<30)+(4<<20)
            assert shutil.disk_usage(bigroot).free>member*3,('free space',shutil.disk_usage(bigroot).free,member*3)
            big=bigroot/'large.zip';dest64=bigroot/'out';dest64.mkdir()
            name=b'big/stored.bin'
            extra=b'\x01\x00\x10\x00'+struct.pack('<QQ',member,member)
            head=struct.pack('<IHHHHHIIIHH',0x04034b50,45,0,0,0,0x21,0,Z32,Z32,len(name),len(extra))+name+extra
            digest=hashlib.sha256();crc=0;left=member;block=0;step=8<<20
            with open(big,'wb') as f:
                f.write(head)
                while left:
                    take=min(step,left)
                    chunk=(block.to_bytes(8,'little')*((take+7)//8))[:take]
                    f.write(chunk);digest.update(chunk);crc=zlib.crc32(chunk,crc)
                    left-=take;block+=1
                f.seek(14);f.write(struct.pack('<I',crc&0xFFFFFFFF))
                f.seek(0,2)
                f.write(local(b'tail.txt',b'after the divide'))
            assert big.stat().st_size>Z32+56,big.stat().st_size
            before=digest_of(big)
            result=call(big,dest=str(dest64),name='large-out.zip')
            assert result['recovered']==2,result
            assert digest_of(big)==before,'source modified'
            copy=dest64/'large-out.zip'
            info=check_copy(copy,[name,b'tail.txt'])
            assert info['zip64'] and info['entries'][0]['size']==member,info['entries'][0]
            assert info['entries'][1]['offset']>Z32,info['entries'][1]
            assert (copy.stat().st_mode&0o777)==0o600
            assert copy.stat().st_size>Z32,'copy is not large'
            with zipfile.ZipFile(copy) as z:
                assert z.namelist()==[name.decode(),'tail.txt']
                assert z.read('tail.txt')==b'after the divide'
                got=0;h=hashlib.sha256()
                with z.open(name.decode()) as stream:
                    for chunk in iter(lambda:stream.read(1<<20),b''):h.update(chunk);got+=len(chunk)
                assert got==member and h.hexdigest()==digest.hexdigest(),('payload mismatch',got)
                assert z.testzip() is None
            assert not list(dest64.glob('.7zip-recover-*'))
            print('RECOVER LARGE OK: 4 GiB stored member, zip64 sizes and offset, payload verified')
print('RECOVER ZIP OK')