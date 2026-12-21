#!/bin/sh
# Build the desktop RPM from this checkout and its tested Linux core archive.
set -eu
archive=Rusty-office-0.1.0-alpha.10-linux-x86_64.tar.gz
dir="$PWD/target/desktop-rpm"
mkdir -p "$dir"/BUILD "$dir"/RPMS "$dir"/SOURCES "$dir"/SPECS "$dir"/SRPMS "$dir"/rpmdb
stage=$(mktemp -d "$dir/tmp.XXXXXXXX")
trap 'rm -rf "$stage"' EXIT
tar -xzf "target/core/$archive" -C "$stage"
core="$stage/${archive%.tar.gz}"
grep -Fq "$(git rev-parse HEAD)" "$core/СТАРТ.txt"
for file in rusty-office librusty_office.so; do
    cmp "$core/$file" "target/optimized/release/$file"
done
out="$stage/desktop"
doc="$out/share/doc/rusty-office"
mkdir -p "$doc"
cp -R "$core"/notices "$core"/tests docs packaging examples include README.md Cargo.lock "$doc/"
install -m644 desktop/common/LICENSE-Lucide.txt "$doc/notices/"
install -Dm755 "$core/rusty-office" "$out/bin/rusty-office"
install -Dm755 "$core/librusty_office.so" "$out/lib64/librusty_office.so"
install -Dm644 include/rusty_office.h "$out/include/rusty_office.h"
cmp "$core/include/rusty_office.h" include/rusty_office.h
for app in blue green; do
    name=rusty-office-$app
    desktop-file-validate "desktop/$app/$name.desktop"
    install -Dm755 "target/desktop/$app/$name" "$out/bin/$name"
    install -Dm644 "desktop/$app/$name.desktop" "$out/share/applications/$name.desktop"
    install -Dm644 "desktop/$app/$name.svg" "$out/share/icons/hicolor/scalable/apps/$name.svg"
done
chmod -R a+rX "$out"
tar -czf "$dir/SOURCES/desktop.tar.gz" -C "$stage" desktop
rpmbuild -bb --define "_dbpath $dir/rpmdb" --define "_topdir $dir" --define "_buildhost builder" packaging/desktop.spec
