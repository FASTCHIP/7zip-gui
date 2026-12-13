"""Cross-check packaging and the offline guest before a build."""
from pathlib import Path
import re

root = Path(__file__).resolve().parents[1]
def read(path):
    return (root / path).read_text(encoding='utf-8')

def field(pattern, text):
    match = re.search(pattern, text)
    if not match:
        raise ValueError(pattern)
    return match.group(1)

cmake = read('CMakeLists.txt')
spec = read('packaging/rpm/7zip-gui.spec')
base = field(r'project\(7zip-gui VERSION ([\d.]+)', cmake)
version = field(r'SEZ7_VERSION="([^"]+)"', cmake).replace('${PROJECT_VERSION}', base)
release = field(r'(?m)^Release:\s+([^%\s]+)', spec)
assert field(r'(?m)^Version:\s+([\d.]+)', spec) == base
rpm = f'{base}-{release}.red80'
assert f'= {rpm};' in read('tests/guest-init.sh'), f'Guest must test {rpm}'
for suffix in (f'{rpm}.x86_64.rpm', f'{version}-x86_64.AppImage', f'{version}-sources.tar.gz'):
    assert '7zip-gui-' + suffix in read('README.md'), suffix
print('RELEASE_IDENTITY_OK', version, rpm)
