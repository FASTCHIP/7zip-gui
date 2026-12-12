import importlib.util
import secrets
import sys
import tempfile
from pathlib import Path

spec = importlib.util.spec_from_file_location('worker', Path(__file__).resolve().parents[1]/'src/worker.py')
assert spec and spec.loader
w = importlib.util.module_from_spec(spec)
spec.loader.exec_module(w)
if len(sys.argv)>1:
    w.EXE=sys.argv[1]
w.send=lambda **k: None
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
        return w.run(dict(op=op,paths=list(map(str,paths)),dest=str(dst),**kw))
    def fails(fn):
        try: fn()
        except (ValueError,OSError): return
        raise AssertionError('expected rejection')
    arc=dst/'secure.7z'
    pw=secrets.token_hex(16)
    run('add',[src],name=arc.name,password=pw)
    fails(lambda:run('list',[arc],password='wrong'))
    items=run('list',[arc],password=pw)['items']
    assert any(i['path']=='вход/тест 1.txt' for i in items)
    run('test',[arc],password=pw)
    fails(lambda:run('extract',[arc],password=pw,limit=4))
    fails(lambda:run('extract',[arc],password=pw,count=1))
    assert not (dst/src.name).exists()
    run('extract',[arc],password=pw,members=['вход/тест 1.txt'])
    assert (dst/src.name/a.name).read_text()=='hello' and not (dst/src.name/b.name).exists()
    run('add',[a],name='case.zip',password=pw)
    assert run('list',[dst/'case.zip'])['items'][0]['encrypted']
    fails(lambda:run('test',[dst/'case.zip'], password='wrong'))
    run('test',[dst/'case.zip'],password=pw)
    (dst/'broken.7z').write_bytes(b'bad')
    fails(lambda:run('extract',[dst/'broken.7z']))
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
    print('jobs OK',w.EXE)
