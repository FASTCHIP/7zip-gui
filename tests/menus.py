import subprocess,sys
from pathlib import Path
for api in ['caja','nautilus','nemo','thunarx']:
    module=Path(sys.argv[1])/('lib7zip-gui-'+api+'.so')
    symbols=subprocess.check_output(['nm','-D',module],text=True)
    for entry in ['initialize','shutdown','list_types']:
        prefix='thunar_extension' if api=='thunarx' else api+'_module'
        assert ' T '+prefix+'_'+entry in symbols
    assert 'Py_Initialize' not in symbols
