import subprocess,sys
from pathlib import Path
for api in ['caja','nautilus','nemo','thunarx']:
    module=Path(sys.argv[1])/('lib7zip-gui-'+api+'.so')
    symbols=subprocess.check_output(['nm','-D',module],text=True)
    for entry in ['initialize','shutdown','list_types']:
        prefix='thunar_extension' if api=='thunarx' else api+'_module'
        assert ' T '+prefix+'_'+entry in symbols
    assert 'Py_Initialize' not in symbols
    data=module.read_bytes()
    assert b'menu.ini' in data, 'menu preferences missing'
    assert 'g_string_free_and_steal' not in symbols, 'Use the GLib 2.74-compatible entry point'
    for verb in (b'add-7z',b'add-zip',b'add-volume',b'split',b'combine'):
        assert verb+b'\0' in data,verb
plugin=Path(sys.argv[1])/'7zip-gui-kio.so'
if plugin.exists():
    info=subprocess.check_output(['readelf','-d',plugin],text=True)
    assert 'RUNPATH' not in info and 'RPATH' not in info
    assert 'libKF5KIOWidgets.so.5' in info
root=Path(__file__).resolve().parents[1]/'packaging'/'context-menu'
for group, verbs, arg in [('add',['add','add-7z','add-zip','add-volume'],'%F'),('parts',['split','combine'],'%f')]:
    text=(root/f'7zip-{group}.desktop').read_text().splitlines()
    for verb in verbs:
        assert f'Exec=/usr/bin/7zip-gui {verb} {arg}' in text
        assert f'[Desktop Action {verb}]' in text
