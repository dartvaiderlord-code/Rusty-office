# Packages the tested Linux tarball, without building or running code as root.
%global _binary_payload w6.gzdio
%global _build_id_links none
%global debug_package %{nil}
%global __os_install_post %{nil}
%global bundle Rusty-office-0.1.0-alpha.10-linux-x86_64
Name: rusty-office
Version: 0.1.0
Release: alt0.10.alpha
Summary: Rusty-office Word and Excel core, command line and C API (alpha)
License: NOASSERTION
URL: https://github.com/dartvaiderlord-code/Rusty-office
Source0: %{bundle}.tar.gz
ExclusiveArch: x86_64
AutoReqProv: no
Requires: glibc-core >= 2.32, glibc-pthread >= 2.32, libgcc1

%description
Local OOXML editing, backups, native Word rendering and optional
LibreOffice print previews. This is a pre-release build without a GUI.

%prep
%setup -q -n %{bundle}

%install
install -Dm755 rusty-office "%{buildroot}/usr/bin/rusty-office"
install -Dm755 librusty_office.so "%{buildroot}/usr/lib64/librusty_office.so"
install -Dm644 include/rusty_office.h "%{buildroot}/usr/include/rusty_office.h"
mkdir -p "%{buildroot}/usr/share/doc/rusty-office"
cp -R docs examples packaging README.md notices include tests Cargo.lock "%{buildroot}/usr/share/doc/rusty-office/"

%files
%defattr(-,root,root,-)
/usr/bin/rusty-office
/usr/lib64/librusty_office.so
/usr/include/rusty_office.h
/usr/share/doc/rusty-office
