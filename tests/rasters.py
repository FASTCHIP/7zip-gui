"""Independent image fixtures; test the worker from the unpacked RPM as well."""
from pathlib import Path
import base64,json,subprocess as sp,sys,tempfile,zipfile
exe=Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory() as work:
    root=Path(work)
    arc=root/'gallery.zip'
    with zipfile.ZipFile(arc,'w') as archive:
        for suffix in ['jpg','gif','bmp','png']:
            name='sample.'+suffix
            sp.run(['magick','-size','1600x800','gradient:#104867-#fbd687',str(root/name)],check=True)
            archive.write(root/name,name)
    for suffix in ['jpg','gif','bmp','png']:
        req={'op':'preview','raster':True,'paths':[str(arc)],'members':['sample.'+suffix]}
        p=sp.run([exe],input=json.dumps(req)+'\n',text=True,capture_output=True,timeout=10)
        result=json.loads(p.stdout.splitlines()[-1])
        assert p.returncode==0 and result['done'],(suffix,result.get('error'),p.stderr[:120])
        assert (result['width'],result['height'])==(1280,640)
        assert (result['originalWidth'],result['originalHeight'])==(1600,800)
        raw=base64.b64decode(result['rgba'],validate=True)
        assert len(raw)==1280*640*4 and raw[0]<50 and raw[-4]>220 and raw[3]==255
        print('RASTER OK',suffix)
