# rpmbuild 4.20, inputs prepared by desktop-rpm.sh
%global _binary_payload w6.gzdio
%global _build_id_links none
%global debug_package %{nil}
%global __os_install_post %{nil}
Name: rusty-office
Version: 0.1.0
Release: alt0.10.alpha
Summary: Rusty Office Blue and Green for ALT Workstation 10.4
License: NOASSERTION
URL: https://github.com/dartvaiderlord-code/Rusty-office
Source0: desktop.tar.gz
ExclusiveArch: x86_64
AutoReqProv: no
Requires: glibc-core >= 2.32, glibc-pthread >= 2.32, libgcc1, libstdc++6
Requires: libqt5-core >= 5.15, libqt5-gui, libqt5-widgets, libqt5-svg, libqt5-xcbqpa
Requires: libzip5, fontconfig, fonts-ttf-liberation, qt5-translations

%description
Two offline Qt desktop editors for DOCX and XLSX, the Rusty-office
command line tool, shared library and C header. Experimental release.

%prep
%setup -q -n desktop

%install
mkdir -p "%{buildroot}/usr"
cp -R * "%{buildroot}/usr/"

%files
%defattr(-,root,root,-)
/usr/bin/rusty-office
/usr/bin/rusty-office-blue
/usr/bin/rusty-office-green
/usr/lib64/librusty_office.so
/usr/include/rusty_office.h
/usr/share/applications/rusty-office-*.desktop
/usr/share/icons/hicolor/scalable/apps/rusty-office-*.svg
/usr/share/doc/rusty-office
