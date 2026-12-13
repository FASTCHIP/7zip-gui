"""Build-time only: stage relocatable private Qt runtime and optional host menus."""
from pathlib import Path
import shutil, subprocess, sys, os, hashlib, tarfile, re
from qt import inputs, MODULES, FLAGS, sha, VERSION
build,root=map(lambda p:Path(p).resolve(),sys.argv[1:3])
source=Path(__file__).resolve().parents[1]
app_match=re.search(r'add_compile_definitions\(SEZ7_VERSION="([^"]+)"',(source/'CMakeLists.txt').read_text())
if not app_match: raise SystemExit('Missing SEZ7_VERSION in CMakeLists.txt')
app_version=app_match.group(1)
placeholder=re.search(r'\$\{(\w+)\}',app_version)
if placeholder:
    cache={line.split('=',1)[0].split(':')[0]:line.split('=',1)[1] for line in (build/'CMakeCache.txt').read_text().splitlines() if '=' in line and not line.startswith(('#','/'))}
    app_version=app_version.replace('${'+placeholder.group(1)+'}',cache.get('CMAKE_'+placeholder.group(1),''))
if '$' in app_version or not app_version: raise SystemExit('Unresolved app version')
portable='--appimage' in sys.argv
if 'BUILD_TESTING:BOOL=OFF' not in (build/'CMakeCache.txt').read_text().splitlines():
    raise SystemExit('Bundle requires -DBUILD_TESTING=OFF')
qt=Path((build/'private-qt.txt').read_text()).resolve(strict=True)
archives=source/'third_party/qt'
inputs(archives)
prefix=root/'usr/libexec/7zip-gui'
if prefix.exists(): raise SystemExit('Use an empty staging directory')
subprocess.run(['cmake','--install',str(build),'--prefix',str(prefix)],check=True)
licenses=prefix/'share/7zip-gui/licenses'
for part in ['applications','icons','kio']:
    src=prefix/'share'/part
    if part=='kio' and not src.exists():continue
    if portable and part=='kio':shutil.rmtree(src);continue
    shutil.copytree(src,root/'usr/share'/part,dirs_exist_ok=True)
    shutil.rmtree(src)
if (prefix/'lib64').exists():
    if not portable:shutil.copytree(prefix/'lib64',root/'usr/lib64',dirs_exist_ok=True)
    shutil.rmtree(prefix/'lib64')
lib=prefix/'lib';lib.mkdir(exist_ok=True)
plugins=qt/'plugins'
for rel in [
        'platforms/libqxcb.so','platforms/libqwayland-generic.so','platforms/libqoffscreen.so',
        'wayland-shell-integration/libxdg-shell.so','wayland-shell-integration/libwl-shell.so',
        'wayland-decoration-client/libbradient.so','iconengines/libqsvgicon.so',
        'platforminputcontexts/libcomposeplatforminputcontextplugin.so',
        'platforminputcontexts/libibusplatforminputcontextplugin.so',
        'imageformats/libqjpeg.so','imageformats/libqgif.so','imageformats/libqsvg.so',
        'imageformats/libqico.so']:
    src=(plugins/rel).resolve(strict=True)
    if not src.is_relative_to(qt): raise SystemExit(f'Plugin escapes SDK: {rel}')
    target=prefix/'plugins'/rel
    target.parent.mkdir(exist_ok=True,parents=True)
    shutil.copy2(src,target)
files=[prefix/'bin/7zip-gui',prefix/'bin/worker',*sorted((prefix/'plugins').rglob('*.so'))]

def dependencies(directory):
    env={'LC_ALL':'C','PATH':'/usr/bin:/bin','LD_LIBRARY_PATH':str(directory)}
    libs=subprocess.check_output(['ldd',*files],text=True,env=env)
    if 'not found' in libs: raise SystemExit(libs)
    found=set()
    for line in libs.splitlines():
        words=line.split()
        if len(words)>2 and words[1]=='=>' and words[0].startswith('libQt5'):
            if not Path(words[2]).resolve(strict=True).is_relative_to(directory.resolve()):
                raise SystemExit(f'Host Qt dependency: {line}')
            found.add(words[0])
    if not {'libQt5Core.so.5','libQt5Widgets.so.5','libQt5WaylandClient.so.5','libQt5XcbQpa.so.5'}<=found:
        raise SystemExit('Incomplete Qt closure')
    return found

needed=dependencies(qt/'lib')
for name in sorted(needed): shutil.copy2(qt/'lib'/name,lib/name)
if dependencies(lib)!=needed: raise SystemExit('Staged Qt dependency mismatch')
for package in ['dejavu-sans-fonts','dejavu-sans-mono-fonts','google-noto-cjk-fonts-common','google-noto-color-emoji-fonts']:
    shutil.copytree('/usr/share/licenses/'+package,licenses/package,dirs_exist_ok=True)
manifest=[f'Qt {VERSION}', 'configure: '+' '.join(FLAGS)]
for mod,(rev,digest) in MODULES.items():
    manifest.append(f'https://codeload.github.com/qt/{mod}/tar.gz/{rev} sha256={digest}')
    with tarfile.open(archives/(mod+'.tar.gz'),'r:gz') as archive:
        for member in archive:
            parts=Path(member.name).parts[1:]
            if not member.isfile() or not parts or '..' in parts: continue
            leaf=parts[-1].lower()
            if not (leaf.startswith(('license','copying','copyright','notice','licence')) or leaf=='qt_attribution.json'): continue
            dest=licenses/mod/Path(*parts)
            dest.parent.mkdir(parents=True,exist_ok=True)
            stream=archive.extractfile(member)
            if stream is None: raise SystemExit(f"Empty notice: {member.name}")
            with stream: dest.write_bytes(stream.read())
    if not (licenses/mod/'LICENSE.LGPL3').is_file(): raise SystemExit('Missing Qt license: '+mod)
manifest.append('SDK SHA256 | staged SHA256 | relative path')
for binary in sorted([*lib.glob('libQt5*.so.5'),*files[2:]]):
    rel=binary.relative_to(prefix)
    original=sha(qt/rel)
    if original!=sha(binary): raise SystemExit(f'Qt mismatch: {rel}')
    subprocess.run(['strip','--strip-unneeded','-R','.comment',binary],check=True)
    manifest.append(f'{original} {sha(binary)} {rel}')
(licenses/'sources.txt').write_text('\n'.join(manifest)+'\n')
shutil.copyfile(source/'THIRD_PARTY_NOTICES.md',licenses/'credits.txt')
(prefix/'bin/qt.conf').write_text('[Paths]\nPrefix=..\nPlugins=plugins\nLibraries=lib\n')
launcher=root/('AppRun' if portable else 'usr/bin/7zip-gui')
launcher.parent.mkdir(parents=True,exist_ok=True)
launcher.write_text('''#!/bin/sh
set -eu
base=${0%/*}
case "$base" in /*) ;; *) base=$PWD/$base ;; esac
home="$base/RELATIVE/libexec/7zip-gui"
export LD_LIBRARY_PATH="$home/lib"
export QT_PLUGIN_PATH="$home/plugins"
export QT_QPA_PLATFORM_PLUGIN_PATH="$home/plugins/platforms"
unset QT_QPA_PLATFORMTHEME QT_STYLE_OVERRIDE
exec "$home/bin/7zip-gui" "$@"
'''.replace('RELATIVE','usr' if portable else '..'))
launcher.chmod(0o755)
if portable:
    shutil.copyfile(root/'usr/share/applications/7zip-gui.desktop',root/'7zip-gui.desktop')
    shutil.copyfile(root/'usr/share/icons/hicolor/48x48/apps/7zip-gui.png',root/'7zip-gui.png')
    shutil.copyfile(source/'third_party/AppImage-LICENSE',licenses/'AppImage.txt')
    runtime=(source/'third_party/runtime-x86_64').read_bytes()
    if hashlib.sha256(runtime).hexdigest()!='617aa77314d57c8b8e4fae9c3f0b35af7b30d5529cb69e98f64f92510ed98a46':
        raise SystemExit('Unexpected AppImage runtime digest')
    image=root.parent/f'7zip-gui-{app_version}-x86_64.AppImage'
    image.write_bytes(runtime)
    subprocess.run(['mksquashfs',str(root),str(image),'-offset',str(len(runtime)),'-noappend','-comp','zstd','-Xcompression-level','19','-b','1M','-processors','2','-all-root','-no-progress'],check=True)
    with image.open("r+b") as f: f.write(runtime)
    image.chmod(0o755)
