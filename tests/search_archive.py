"""Exercise literal search against actual files without a filesystem extraction."""
import json,subprocess as sp,sys,tempfile,zipfile,io
from pathlib import Path
worker=Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory() as tmp:
    root=Path(tmp);a=root/'Найти.zip'
    def search(q,content=False,err=None,**kw):
        obj=dict(op='search',paths=[str(a)],query=q,content=content,**kw)
        p=sp.run([worker],input=json.dumps(obj)+'\n',text=True,capture_output=True,timeout=20)
        res=json.loads(p.stdout.splitlines()[-1]);assert p.returncode==(1 if err else 0) and res.get('error')==err,(q,res.get('error'))
        if not err:assert res['done']
        return res
    def paths(r):return [v['path'] for v in r['matches']]
    zbuf=io.BytesIO()
    with zipfile.ZipFile(zbuf,'w') as z:z.writestr('Внутри/точка.txt','Строка для поиска')
    with zipfile.ZipFile(a,'w',zipfile.ZIP_DEFLATED) as z:
        z.writestr('A/Тест [1].TXT','Счёт: 555 / café\nВТОРАЯ СТРОКА');z.writestr('B/Тест [1].TXT','нет')
        z.writestr('A/пусто/',b'');z.writestr('bin.txt',b'\x00\x01caf\xc3\xa9');z.writestr('bad.txt',b'\xffcaf\xc3\xa9')
        z.writestr('large',b'X'*(1048577));z.writestr('inner.zip',zbuf.getvalue());z.writestr('exact',b'a'*1048572+b'END!')
    assert paths(search('тест [1]'))==['A/Тест [1].TXT','B/Тест [1].TXT']
    assert paths(search('A/Тест',caseSensitive=True))==['A/Тест [1].TXT']
    assert not paths(search('*.txt')) and not paths(search('тест',caseSensitive=True))
    assert paths(search('*.txt',wildcard=True))==['A/Тест [1].TXT','B/Тест [1].TXT','bin.txt','bad.txt']
    assert paths(search('A/Тес? [1].TXT',wildcard=True))==['A/Тест [1].TXT']
    assert not paths(search('*.zip',wildcard=True,caseSensitive=True,chain=['inner.zip']))
    assert paths(search('*.TXT',wildcard=True,caseSensitive=True))==['A/Тест [1].TXT','B/Тест [1].TXT']
    search('*.txt',True,err='query',wildcard=True)
    search('*.txt',err='query',wildcard='yes')
    assert search('пусто')['matches'][0]['folder']
    r=search('CAFÉ',True);assert paths(r)==['A/Тест [1].TXT'] and r['skipped']>=3
    assert paths(search('вторая строка',True))==['A/Тест [1].TXT']
    assert paths(search('END!',True))==['exact']
    assert paths(search('строка',True,chain=['inner.zip']))==['Внутри/точка.txt']
    for q in ('','x'*257,'\x00',False):search(q,err='query')
    search('X',True,err='limit',limit=20);search('a',revision='stale',err='changed')
    with zipfile.ZipFile(a,'w') as z:
        for j in range(1010):z.writestr('match-%04d'%j,b'foo')
    for q,flag in [('match',False),('foo',True)]:
        result=search(q,flag);assert result['truncated'] and len(result['matches'])==1000
    with zipfile.ZipFile(a,'w') as z:
        z.writestr('1.txt','AAAAmarker');z.writestr('2.txt','BBBB');z.writestr('3.txt',b'\xef\xbb\xbfBOM utf8')
    assert not paths(search('markerBBBB',True)) and paths(search('bom utf8',True))==['3.txt']
    with zipfile.ZipFile(a,'w') as z:
        for name in ('Папка/😀.TXT','Папка/под/а.txt','*data.txt'):z.writestr(name,b'x')
    assert paths(search('папка/?.txt',wildcard=True))==['Папка/😀.TXT']
    assert paths(search('Папка/*.txt',wildcard=True))==['Папка/😀.TXT']
    assert paths(search('*data.txt',wildcard=True))==['*data.txt']
    assert not paths(search('Папка//*.txt',wildcard=True))
    for count in (999,1000,1001,2001):
        names=['Папка%04d/запись.txt'%i for i in range(count)]
        with zipfile.ZipFile(a,'w') as z:
            for i,name in enumerate(names):
                if i%7==0:z.writestr('other-%04d'%i,b'x')
                z.writestr(name,b'text')
        for q,mask in [('запись',False),('*.txt',True)]:
            page=search(q,wildcard=mask);found=paths(page)
            assert len(found)==min(1000,count) and page['truncated']==(count>1000)
            while page['truncated']:
                token=page['next'];assert token
                page=search(q,wildcard=mask,cursor=token)
                assert 0<len(paths(page))<=1000 and len(found)<count
                found.extend(paths(page))
            assert found==names and not page.get('next')
        assert not paths(search('missing'))
    first=search('запись');token=first['next']
    for kw in [dict(caseSensitive=True),dict(wildcard=True),dict(outer=True)]:
        search('запись',cursor=token,err='changed',**kw)
    search('Папка',cursor=token,err='changed')
    search('запись',True,cursor=token,err='query')
    for bad in (False,'',123,{},'no-such-page'):
        search('запись',cursor=bad,err='query')
    with zipfile.ZipFile(a,'a') as z:z.writestr('new',b'after')
    search('запись',cursor=token,err='changed')
    with io.BytesIO() as large:
        with zipfile.ZipFile(large,'w') as z:
            for i in range(1001):z.writestr('entry%04d'%i,b'x')
        with zipfile.ZipFile(a,'w') as z:
            for item in ('a.zip','b.zip'):z.writestr(item,large.getvalue())
        nested=search('entry',chain=['a.zip'])['next']
        assert paths(search('entry',chain=['a.zip'],cursor=nested))==['entry1000']
        search('entry',chain=['b.zip'],cursor=nested,err='changed')
    a=root/'solid.7z';(root/'A.txt').write_bytes(b'A'*(1048577));(root/'B.txt').write_bytes(b'match inside')
    sp.run([worker.with_name('7zz'),'a','-ms=on','-bso0','--',a,'A.txt','B.txt'],cwd=root,check=True)
    assert paths(search('MATCH',True))==['B.txt']
    search('match',content='false',err='query')
    assert len(list(root.iterdir()))==4
    print('SEARCH OK: UTF-8 names and text, literal, nested, stale, binary, limits, truncation')
