%global debug_package %{nil}
%global _binary_payload w7.xzdio
%global _build_id_links none
%global __provides_exclude_from ^(%{_libexecdir}/z-zip/.*|%{_libdir}/qt5/plugins/kf5/kfileitemaction/z-zip-kio[.]so)$
# Optional host plugin: do not install the KDE desktop on a MATE system.
%global __requires_exclude_from ^%{_libdir}/qt5/plugins/kf5/kfileitemaction/z-zip-kio[.]so$
%global __requires_exclude ^(libQt5.*|7z[.]so.*)$
%global __brp_check_rpaths %{nil}
Name: z-zip
Version: 1.5.0
Release: 1%{?dist}
Summary: Z-ZIP standalone archive manager for RED OS 8
Provides: 7zip-gui = %{version}-%{release}
Obsoletes: 7zip-gui <= %{version}
License: GPL-3.0-or-later AND LGPL-2.1-or-later AND LGPL-3.0-only AND GPL-2.0-or-later AND BSD-3-Clause AND BSD-2-Clause AND MIT AND LicenseRef-unRAR AND OFL-1.1 AND Bitstream-Vera
URL: https://github.com/FASTCHIP/z-zip
Source0: %{name}-%{version}.tar.gz
BuildRequires: kf5-kio-devel kf5-kcoreaddons-devel
BuildRequires: gcc-c++ make cmake python3 binutils glib2-devel perl-core tar gzip
BuildRequires: libX11-devel libxcb-devel xcb-util-devel xcb-util-image-devel xcb-util-keysyms-devel xcb-util-renderutil-devel xcb-util-wm-devel
BuildRequires: libxkbcommon-devel libxkbcommon-x11-devel wayland-devel wayland-protocols-devel fontconfig-devel freetype-devel dbus-devel libXext-devel libXrender-devel libXfixes-devel libXi-devel libXrandr-devel
BuildRequires: dejavu-sans-mono-fonts dejavu-sans-fonts google-noto-cjk-fonts-common google-noto-color-emoji-fonts
ExclusiveArch: x86_64
%description
Z-ZIP: local archive operations with bundled 7-Zip, Qt and native desktop integrations.
%prep
%autosetup
%build
python3 packaging/qt.py verify
%if 0%{?sez7_use_sdk}
qt="%{sez7_qt_root}"
%else
python3 packaging/qt.py build --work qt-build
qt="$PWD/qt-build/private"
%endif
cmake -S . -B release -DSEZ7_QT_ROOT="$qt" -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DKF5_MENU=ON %{?extra_cmake}
cmake --build release -j4
%install
python3 packaging/bundle.py release %{buildroot}
%files
%{_bindir}/z-zip
%{_libexecdir}/z-zip
%{_datadir}/applications/z-zip.desktop
%{_datadir}/icons/hicolor/*/apps/z-zip.png
%{_libdir}/qt5/plugins/kf5/kfileitemaction/z-zip-kio.so
%{_libdir}/caja/extensions-2.0/libz-zip-caja.so
%{_libdir}/nemo/extensions-3.0/libz-zip-nemo.so
%{_libdir}/nautilus/extensions-4/libz-zip-nautilus.so
%{_libdir}/thunarx-3/libz-zip-thunarx.so
%changelog
* Fri Dec 18 2026 FASTCHIP - 1.5.0-1
- Add UDF ISO images, >4 GiB files, symlinks and El Torito boot; encrypted/multi-volume conversion; UI profiles; CI
* Fri Dec 18 2026 FASTCHIP - 1.4.1-1
- Fix folder switching: Linux path selector lists mount points and adds a folder chooser
* Fri Dec 18 2026 FASTCHIP - 1.4.0-1
- Convert archive contents; Rock Ridge POSIX metadata in ISO; unified Linux desktop menus
* Fri Dec 18 2026 FASTCHIP - 1.3.0-1
- ISO 9660/Joliet image creation; archive add/compress actions in the Explorer menu
* Mon Dec 14 2026 FASTCHIP - 1.2.0-1
- ZIP64 directory recovery, graphical SFX for Linux and Windows, streamed .tar.* creation, measured compatibility and performance
* Mon Dec 14 2026 FASTCHIP - 1.2.0-0.1.dev
- Development snapshot: ZIP64 directory recovery and 1.2.0 identity
* Mon Dec 14 2026 FASTCHIP - 1.1.0-1
- Encryption-aware nested updates, LZMA match finder controls, safe leftover sweep
* Sun Dec 13 2026 FASTCHIP - 1.0.0-1
- Align application, RPM and offline guest versions for 1.0.0
* Sun Dec 13 2026 FASTCHIP - 1.0.0-0.13.rc13
- Roll back only the volumes a failed publication wrote, never foreign files
* Sun Dec 13 2026 FASTCHIP - 1.0.0-0.12.rc12
- Protected volume copies, LZMA fast bytes and local folder comparison
* Sun Dec 13 2026 FASTCHIP - 1.0.0-0.11.rc11
- Edit and re-split byte-split 7z/ZIP sets as a verified new directory, guard all input parts
* Sun Dec 13 2026 FASTCHIP - 1.0.0-0.10.rc10
- Add console SFX, solid controls, verified folder sync, batch hashes and benchmark UI
* Sun Dec 13 2026 FASTCHIP - 1.0.0-0.9.rc9
- Search archives, recover ZIP32 directories, update encrypted and nested archives and ordinary TARs
* Sat Dec 12 2026 FASTCHIP - 1.0.0-0.8.rc8
- Bound extraction resources, verify large workloads, recover interrupted GUI updates
* Sat Dec 12 2026 FASTCHIP - 1.0.0-0.7.rc7
- Dynamic menus in five file managers; per-user associations and command visibility
* Sat Dec 12 2026 FASTCHIP - 1.0.0-0.6.rc6
- Compression profiles, process control, bounded image viewer, archive metadata and external editor
* Sat Dec 12 2026 FASTCHIP - 1.0.0-0.5.rc5
- Edit and verify single-volume archives, browse nested images and copy via drag and drop
* Sat Dec 12 2026 FASTCHIP - 1.0.0-0.4.rc4
- Build against pinned private Qt; include source hashes, notices and quick menu actions
* Sat Dec 12 2026 FASTCHIP - 1.0.0-0.3.rc3
- File tools, internal help, independent artwork, Qt manifest and image tests
* Sat Dec 12 2026 FASTCHIP - 1.0.0-0.2.rc2
- Verify compound archives and detect stale sources and conflicts
* Sat Dec 12 2026 FASTCHIP - 1.0.0-0.1.rc1
- Standalone engine, codecs, Qt and native desktop modules

* Sat Dec 12 2026 Hermes <hermes@localhost> - 0.3.0-1
- Background jobs, AES, limits, navigation, copy and move, desktop adapters

* Sat Dec 12 2026 Hermes <hermes@localhost> - 0.2.3-1
- Credit FASTCHIP and link the project in About
- Protect local files and archive operations; remove selection logging

* Sat Dec 12 2026 Hermes <hermes@localhost> - 0.2.2-1
- Context menu: proper "7-Zip" submenu via python-caja extension
  (/usr/share/caja-python/extensions/init_7zip.py) instead of the generic
  "Caja-Actions actions" wrapper; requires python3-caja from the repo
- CLI verbs for the context menu: open / test / extract-here / extract-folder /
  extract-to / add

* Sat Dec 12 2026 Hermes <hermes@localhost> - 0.2.1-1
- OS context-menu integration: "7-Zip" submenu in the Caja (MATE/RED OS 8)
  file manager via caja-actions, mirroring the Windows 7-Zip shell extension
- CLI verbs for the context menu: open / test / extract-here / extract-folder /
  extract-to / add

* Sat Dec 12 2026 Hermes <hermes@localhost> - 0.2.0-1
- Russian UI by default; language switch (ru/en) in the Options dialog
- Embedded translations with proper ru/en plural forms
- Window geometry and panel paths preserved on language switch

* Fri Dec 11 2026 Hermes <hermes@localhost> - 0.1.0-1
- Skeleton: QMainWindow + menu bar per 7-zip.chm fm/menu.htm
- Panels, themes, scaling, 7zz backend; bundled fonts, icon, CHM help