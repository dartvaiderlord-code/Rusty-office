# Built natively on ALT p10 from the files staged by red-rpm.sh.
Name: rusty-office-red
Version: 0.6.0
Release: alt1
Summary: Red viewer for office documents, PDF and DjVu
License: NOASSERTION
Group: Office
URL: https://github.com/dartvaiderlord-code/Rusty-office
Source: red.tar.gz
ExclusiveArch: x86_64
AutoReqProv: no
Requires: glibc-core >= 2.32, glibc-pthread >= 2.32, libgcc1, libstdc++6
Requires: libqt5-core >= 5.15, libqt5-gui, libqt5-widgets, libqt5-svg, libqt5-xcbqpa
Requires: libcups, libcairo, libpoppler8-glib, glib2, libgio
Requires: libpoppler1-qt5, fontconfig, fonts-ttf-liberation, qt5-translations
Requires: /usr/bin/libreoffice, libzip5, freexl, libgsf, libdjvu, wv, catdoc, desktop-file-utils
Requires: tesseract, tesseract-langpack-ru, tesseract-langpack-en

# Keep the published engine intact. Do not export it as a system library.
%add_debuginfo_skiplist %_libdir/%name
%brp_strip_none %_libdir/%name/librusty_office.so

%description
Rusty Office Red opens documents, spreadsheets, PDF and DjVu files. It uses
a private copy of Rusty Office alpha.7 and the system LibreOffice for
spreadsheet rendering and legacy import. Includes a Qt PDF reader and CUPS batch printing.

%prep
%setup -q -n red

%install
install -d %buildroot%_bindir %buildroot%_libdir/%name
install -m755 %name librusty_office.so %buildroot%_libdir/%name/
ln -s ../lib64/%name/%name %buildroot%_bindir/%name
install -Dp -m644 %name.desktop %buildroot%_desktopdir/%name.desktop
install -Dp -m644 red.svg %buildroot%_iconsdir/hicolor/scalable/apps/%name.svg
install -d %buildroot%_defaultdocdir/%name
cp -R doc/. %buildroot%_defaultdocdir/%name/
chmod -R u=rwX,go=rX %buildroot%_defaultdocdir/%name

%files
%_bindir/%name
%_libdir/%name
%_desktopdir/%name.desktop
%_iconsdir/hicolor/scalable/apps/%name.svg
%_defaultdocdir/%name
