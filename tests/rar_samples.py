"""Optional external tests: libarchive v3.8.1 fixtures and independent unrar."""
import binascii, json, subprocess, sys, tempfile
from pathlib import Path
exe=Path(sys.argv[1]).resolve(); fixtures=Path(sys.argv[2])
for case in ['rar5_stored','rar5_compressed','rar5_multiple_files_solid','rar5_multiarchive','rar5_multiarchive_solid','rar_multivolume']:
    with tempfile.TemporaryDirectory() as t:
        d=Path(t); pattern='test_read_format_'+case
        files=sorted(fixtures.glob(pattern+'.part*.rar.uu')) or [fixtures/(pattern+'.rar.uu')]
        for f in files:
            data=f.read_bytes().splitlines(); start=next(i for i,line in enumerate(data) if line.startswith(b'begin '))
            (d/f.stem).write_bytes(b''.join(binascii.a2b_uu(line) for line in data[start+1:] if line not in (b'end',b'`',b' ')))
        src=d/files[0].stem; dest=d/'ours'; ref=d/'ref';dest.mkdir();ref.mkdir()
        subprocess.run(['unrar','x','-idq','-p-',str(src),str(ref)+'/'],check=True,timeout=30)
        def invoke(op):
            p=subprocess.run([exe],input=json.dumps(dict(op=op,paths=[str(src)],dest=str(dest)))+'\n',text=True,capture_output=True,timeout=30)
            return json.loads(p.stdout.splitlines()[-1])
        def tree(folder):return {p.relative_to(folder):p.read_bytes() for p in folder.rglob('*') if p.is_file() and not p.is_symlink()}
        for op in ('list','test','extract'):
            result=invoke(op);assert result.get('done'),(case,op,result)
        # Legacy RAR stores a link target as bytes. Never materialize the symlink.
        for link in ref.rglob('*'):
            if link.is_symlink():
                plain=dest/link.relative_to(ref)
                assert not plain.is_symlink() and plain.read_bytes()==str(link.readlink()).encode()
                plain.unlink()
        assert tree(ref) and tree(ref)==tree(dest),(case,[(str(k),len(v)) for k,v in tree(ref).items()],[(str(k),len(v)) for k,v in tree(dest).items()])
        print(case,len(files),'volumes',len(tree(ref)),'files OK',flush=True)
        if len(files)>1:
            (d/files[1].stem).unlink();assert invoke('test').get('error'),case
