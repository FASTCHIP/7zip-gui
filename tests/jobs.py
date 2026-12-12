import json, secrets, subprocess, sys, tempfile
from pathlib import Path
exe = str(Path(sys.argv[1]).resolve())
def invoke(req):
    p=subprocess.run([exe],input=json.dumps(req)+'\n',text=True,capture_output=True,timeout=25)
    assert p.stdout and p.returncode in (0,1), (p.returncode,p.stderr)
    result=json.loads(p.stdout.splitlines()[-1])
    if 'error' in result: raise ValueError(result['error'])
    assert result.get('done') and p.returncode==0
    return result

with tempfile.TemporaryDirectory() as tmp:
    root=Path(tmp)
    src=root/'вход'
    src.mkdir()
    a=src/'тест 1.txt'
    a.write_text('hello')
    b=src/'b'
    b.write_bytes(b'world')
    dst=root/'out'
    dst.mkdir()
    def run(op, paths, **kw):
        return invoke(dict(op=op,paths=list(map(str,paths)),dest=str(dst),**kw))
    def fails(fn):
        try: fn()
        except (ValueError,OSError): return
        raise AssertionError('expected rejection')
    arc=dst/'secure.7z'
    pw=secrets.token_hex(16)
    run('add',[src],name=arc.name,password=pw)
    def expect_error(operation, path, reason):
        try: run(operation,[path])
        except ValueError as err: assert str(err)==reason,(operation,err)
        else: raise AssertionError('missing failure')
    expect_error('list',arc,'password')
    fails(lambda:run('list',[arc],password='wrong'))
    items=run('list',[arc],password=pw)['items']
    assert any(i['path']=='вход/тест 1.txt' for i in items)
    import base64
    member='вход/тест 1.txt'
    fails(lambda:run('preview',[arc],members=[member]))
    preview=run('preview',[arc],password=pw,members=[member])
    assert base64.b64decode(preview['preview'],validate=True)==b'hello'
    for selection in ([],['вход'],['missing'],[member,member],['../bad']):
        fails(lambda:run('preview',[arc],password=pw,members=selection))
    assert not (dst/'вход').exists()
    run('test',[arc],password=pw)
    fails(lambda:run('extract',[arc],password=pw,limit=4))
    fails(lambda:run('extract',[arc],password=pw,count=1))
    assert not (dst/src.name).exists()
    run('extract',[arc],password=pw,members=['вход/тест 1.txt'])
    assert (dst/src.name/a.name).read_text()=='hello' and not (dst/src.name/b.name).exists()
    run('add',[a],name='case.zip',password=pw)
    assert run('list',[dst/'case.zip'])['items'][0]['encrypted']
    expect_error('test',dst/'case.zip','password')
    fails(lambda:run('test',[dst/'case.zip'], password='wrong'))
    run('test',[dst/'case.zip'],password=pw)
    (dst/'broken.7z').write_bytes(b'bad')
    expect_error('extract',dst/'broken.7z','backend')
    run('copy',[src],policy='skip')
    assert (dst/src.name/b.name).read_bytes()==b'world'
    run('copy',[a,b])
    a.write_text('changed')
    fails(lambda:run('move',[a,b],policy='cancel'))
    run('move',[a,b],policy='skip')
    assert a.exists() and b.exists() and (dst/a.name).read_text()=='hello'
    run('copy',[a],policy='rename')
    assert (dst/'тест 1 (1).txt').read_text()=='changed'
    run('move',[a],policy='replace')
    assert not a.exists() and (dst/a.name).read_text()=='changed'
    fails(lambda:run('copy',[root]))
    assert not list(dst.glob('.7zip-*'))
    import zipfile
    viewarc=root/'view.zip'
    with zipfile.ZipFile(viewarc,'w',zipfile.ZIP_DEFLATED) as z:
        z.writestr('folder/literal*.txt','<b>Привет</b>')
        z.writestr('folder/empty',b'')
        z.writestr('folder/data',bytes(range(256)))
        z.writestr('folder/large',b'X'*1048577)
    for key,expected in [('literal*.txt','<b>Привет</b>'.encode()),('empty',b''),('data',bytes(range(256)))]:
        r=run('preview',[viewarc],members=['folder/'+key])
        assert base64.b64decode(r['preview'],validate=True)==expected
    try: run('preview',[viewarc],members=['folder/large'])
    except ValueError as ex: assert str(ex)=='limit'
    else: raise AssertionError('preview size limit')
    assert not (dst/'folder').exists()
    print('preview OK: encrypted, UTF-8, wildcard, binary, empty, missing, oversized')
    import zlib,struct
    def chunk(tag,body):return struct.pack('>I',len(body))+tag+body+struct.pack('>I',zlib.crc32(tag+body))
    def png(width):
        return (b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR',struct.pack('>IIBBBBB',width,1,8,2,0,0,0))+
                chunk(b'IDAT',zlib.compress(b'\0\xff\0\0\0\xff\0'))+chunk(b'IEND',b''))
    with zipfile.ZipFile(viewarc,'w',zipfile.ZIP_DEFLATED) as z:
        z.writestr('two.png',png(2));z.writestr('bomb.png',png(100000));z.writestr('fake.jpg',b'<svg/>')
    info=run('list',[viewarc])
    assert info['summary']['files']==3 and info['summary']['packed']==viewarc.stat().st_size
    assert info['summary']['volumes']==1 and info['summary']['methods']
    pixels=run('preview',[viewarc],members=['two.png'],raster=True)
    assert pixels['width']==2 and pixels['height']==1 and base64.b64decode(pixels['rgba'])==bytes.fromhex('ff0000ff00ff00ff')
    for key in ['bomb.png','fake.jpg']:fails(lambda:run('preview',[viewarc],members=[key],raster=True))
    for name in ['broken.png','misleading.gif','bad.bmp']:
        with zipfile.ZipFile(viewarc,'w') as z:z.writestr(name,b'BM\x00\x00\x00')
        fails(lambda:run('preview',[viewarc],members=[name],raster=True))
    print('bounded raster preview and archive summary OK')
    print('jobs OK',exe)

    for suffix in ('7z','zip','tar','wim','gz','bz2','xz','zst','tar.gz','tar.xz','tar.bz2','tar.zst','7z.001','zip.001','br','lz4','lz','tar.br','tar.lz4','tar.lz'):
        name='sample.'+suffix.removesuffix('.001')
        arc=dst/name
        if arc.exists(): arc.unlink()
        vol=1 if suffix.endswith('.001') else 0
        data=secrets.token_bytes(1200000) if vol else b'hello world'*200
        srcfile=root/'sample'
        srcfile.write_bytes(data)
        folder=root/('ex-'+suffix)
        folder.mkdir()
        try:
            run('add',[srcfile],name=name,volume=vol,dict=8,threads=2)
            if vol:
                assert Path(str(arc)+'.002').exists()
                arc=Path(str(arc)+'.001')
            if suffix.startswith('tar.'):
                outer=run('list',[arc],outer=True)['items'];assert len(outer)==1 and outer[0]['path'].endswith('.tar'),outer
            run('test',[arc])
            listing=run('list',[arc]);info=listing['items']
            if vol: assert listing['summary']['volumes']>=2
            if vol:
                fails(lambda:run('preview',[arc],members=['sample']))
            else:
                result=invoke(dict(op='preview',paths=[str(arc)],members=['sample']))
                assert base64.b64decode(result['preview'],validate=True)==data
            invoke(dict(op='extract',paths=[str(arc)],dest=str(folder)))
            assert len(info)==1 and (folder/'sample').read_bytes()==data, (info,list(folder.iterdir()))
            print('PASS',suffix)
        except Exception as e:
            print('FAILED',suffix,repr(e));raise
    if Path('/dev/shm').is_dir() and Path('/dev/shm').stat().st_dev!=root.stat().st_dev:
        with tempfile.TemporaryDirectory(dir='/dev/shm') as tmp2:
            incoming=Path(tmp2)/'data';incoming.mkdir();(incoming/'file').write_bytes(b'test')
            run('move',[incoming]);assert not incoming.exists() and (dst/'data/file').read_bytes()==b'test'
            print('cross-device move OK')
    import zipfile
    with zipfile.ZipFile(root/'bad.zip','w') as z: z.writestr('../outside','no')
    fails(lambda:run('extract',[root/'bad.zip']))
    assert not (root/'outside').exists()
    print('traversal rejected')
    raw=root/'sample.raw'; raw.write_bytes(secrets.token_bytes(24579))
    run('split',[raw],bytes=8192);first=dst/'sample.raw.001'
    assert (dst/'sample.raw.004').stat().st_size==3
    fails(lambda:run('split',[raw],bytes=8192))
    middle=dst/'sample.raw.002';middle.rename(dst/'backup')
    fails(lambda:run('combine',[first]));assert not (dst/raw.name).exists()
    (dst/'backup').rename(middle);run('combine',[first]);copy=dst/raw.name
    assert raw.read_bytes()==copy.read_bytes() and run('compare',[raw,copy])['offset']=='-1'
    fails(lambda:run('combine',[first]));copy.write_bytes(raw.read_bytes()[:-1]);assert int(run('compare',[raw,copy])['offset'])==24578
    copy.write_bytes(b'changed'+raw.read_bytes()[7:]);assert int(run('compare',[raw,copy])['offset'])<7
    print('split, gap, collisions, combine, compare OK')
    import lzma
    embedded=root/'embedded.bin';embedded.write_bytes(b'prefix'+lzma.compress(b'test data')+b'trailer')
    assert 'xz' in run('parser',[embedded])['text'].lower()
