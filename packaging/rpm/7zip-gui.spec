# 7zip-gui — RPM skeleton (finalize in Phase 7).
# Sources: build a tarball 7zip-gui-<version>.tar.gz with a single top-level
# directory 7zip-gui-<version>/ (e.g. `git archive`) into ~/rpmbuild/SOURCES/.
%global debug_package %{nil}

Name:           7zip-gui
Version:        0.3.0
Release:        1%{?dist}
Summary:        GUI replica of the 7-Zip File Manager for RED OS 8
License:        GPL-3.0-or-later
URL:            https://github.com/FASTCHIP/7zip-gui
Source0:        %{name}-%{version}.tar.gz

# 7zip provides /usr/bin/7zz — the archive backend (dependency from the repo).
Requires:       7zip
Requires:       qt5-qtbase
Requires:       qt5-qtbase-gui
Requires:       qt5-qtwayland
Requires:       python3 >= 3.9
Requires:       (python3-caja if caja)
Requires:       (nemo-python if nemo)
Requires:       (nautilus-python if nautilus)
Requires:       (thunarx-python if Thunar)

BuildRequires:  cmake
BuildRequires:  gcc-c++
BuildRequires:  make
BuildRequires:  qt5-qtbase-devel

%description
Faithful GUI replica of 7-Zip File Manager (7zFM.exe) for RED OS 8: two file
panels, menu/toolbar following the official 7-zip.chm, archive operations via
the system 7zip package (7zz CLI).

%prep
%autosetup

%build
mkdir -p %{_target_platform}
pushd %{_target_platform}
%{__cmake} .. -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=%{_prefix}
%{__make} %{?_smp_mflags}
popd

%install
pushd %{_target_platform}
%{make_install}
popd

%files
%{_bindir}/7zip-gui
%{_datadir}/applications/7zip-gui.desktop
%{_datadir}/icons/hicolor/32x32/apps/7zip-gui.png
%{_datadir}/icons/hicolor/48x48/apps/7zip-gui.png
%{_datadir}/fonts/7zip-gui
%{_datadir}/7zip-gui/chm
%{_datadir}/7zip-gui/worker.py
%{_datadir}/caja-python/extensions/init_7zip.py
%{_datadir}/nemo-python/extensions/init_7zip.py
%{_datadir}/nautilus-python/extensions/init_7zip.py
%{_datadir}/thunarx-python/extensions/init_7zip.py
%{_datadir}/kio/servicemenus/7zip-*.desktop

%changelog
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