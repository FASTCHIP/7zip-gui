"""Build-time only: stage relocatable private Qt runtime and optional host menus."""
from pathlib import Path
import shutil, subprocess, sys, os, hashlib
build,root=map(lambda p:Path(p).resolve(),sys.argv[1:3])
source=Path(__file__).resolve().parents[1]
portable='--appimage' in sys.argv
prefix=root/'usr/libexec/7zip-gui'
if prefix.exists(): raise SystemExit('Use an empty staging directory')
subprocess.run(['cmake','--install',str(build),'--prefix',str(prefix)],check=True)
licenses=prefix/'share/7zip-gui/licenses'
for part in ['applications','icons','kio']:
    src=prefix/'share'/part
    if portable and part=='kio':shutil.rmtree(src);continue
    shutil.copytree(src,root/'usr/share'/part,dirs_exist_ok=True)
    shutil.rmtree(src)
if (prefix/'lib64').exists():
    if not portable:shutil.copytree(prefix/'lib64',root/'usr/lib64',dirs_exist_ok=True)
    shutil.rmtree(prefix/'lib64')
lib=prefix/'lib';lib.mkdir(exist_ok=True)
plugins=Path('/usr/lib64/qt5/plugins')
for pat in ['platforms/libqxcb.so','platforms/libqwayland-generic.so','platforms/libqwayland-egl.so','platforms/libqoffscreen.so','wayland-shell-integration/*.so','wayland-decoration-client/*.so','wayland-graphics-integration-client/libqt-plugin-wayland-egl.so','xcbglintegrations/*.so','imageformats/*.so','iconengines/libqsvgicon.so']:
    for plugin in plugins.glob(pat):
        target=prefix/'plugins'/plugin.relative_to(plugins)
        target.parent.mkdir(exist_ok=True,parents=True)
        shutil.copy2(plugin,target)
files=[prefix/'bin/7zip-gui',*list((prefix/'plugins').rglob('*.so'))]
libs=subprocess.check_output(['ldd',*files],text=True)
assert 'not found' not in libs
for line in libs.splitlines():
    words=line.split()
    if len(words)>2 and words[1]=='=>' and words[0].startswith('libQt5'):
        if Path(words[2]).resolve() != (lib/words[0]).resolve(): shutil.copy2(words[2],lib/words[0])
for package in ['qt5-qtbase','qt5-qtwayland','qt5-qtsvg','dejavu-sans-fonts','dejavu-sans-mono-fonts','google-noto-cjk-fonts-common','google-noto-color-emoji-fonts']:
    shutil.copytree('/usr/share/licenses/'+package,licenses/package,dirs_exist_ok=True)
# Track actual providers: do not infer module ownership from a generic Qt package list.
manifest=[]
for base,origin in [(lib,Path('/usr/lib64')),(prefix/'plugins',plugins)]:
    for binary in sorted(base.rglob('*.so*')):
        src=(origin/binary.relative_to(base)).resolve(strict=True)
        digest=hashlib.sha256(src.read_bytes()).hexdigest()
        if hashlib.sha256(binary.read_bytes()).hexdigest()!=digest:raise SystemExit(f'Qt mismatch: {src}')
        owner=subprocess.check_output(['rpm','-qf','--qf','%{SOURCERPM}',str(src)],text=True)
        manifest.append(f'{owner} {digest} {binary.relative_to(prefix)}')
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
    image=root.parent/'7zip-gui-1.0.0-rc3.1-x86_64.AppImage'
    image.write_bytes(runtime)
    subprocess.run(['mksquashfs',str(root),str(image),'-offset',str(len(runtime)),'-noappend','-comp','gzip','-all-root','-no-progress'],check=True)
    with image.open("r+b") as f: f.write(runtime)
    image.chmod(0o755)
