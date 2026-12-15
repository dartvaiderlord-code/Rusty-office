#!/bin/bash
# Run in the source root as a regular user on ALT p10 x86_64.
set -euo pipefail
export LC_ALL=C
umask 022
core=${CORE_DIR:-"$PWD/target/red-core/Rusty-office-0.1.0-alpha.7-linux-x86_64"}
dir="$PWD/target/red-rpm"
lib=target/red/librusty_office.so
expected=7c2b917347fd8be9a1e65b0d2479104e05a0eda86edeb525c808522ad5c9d1f1
echo "$expected  $lib" | sha256sum --check
cmp "$lib" "$core/librusty_office.so"
mkdir -p "$dir"/{BUILD,RPMS,SOURCES,SPECS,SRPMS,tmp}
stage=$(mktemp -d "$dir/tmp/stage.XXXXXX")
trap 'rm -rf "$stage"' EXIT
mkdir -p "$stage/red/doc"
cp target/red/rusty-office-red "$lib" desktop/red/{rusty-office-red.desktop,red.svg} "$stage/red/"
cp -R "$core/notices" docs/red.md desktop/common/LICENSE-Lucide.txt "$stage/red/doc/"
tar -czf "$dir/SOURCES/red.tar.gz" -C "$stage" red
rpmbuild -bb --define "_topdir $dir" --define "_tmppath $dir/tmp" \
    --define "_buildhost alt-p10" packaging/red.spec
rpmfile="$dir/RPMS/x86_64/rusty-office-red-0.3.0-alt1.x86_64.rpm"
rpm -K "$rpmfile"
rpm -qpR "$rpmfile"
cd "$stage"
rpm2cpio "$rpmfile" | cpio -id --quiet './usr/lib64/rusty-office-red/librusty_office.so'
cmp red/librusty_office.so usr/lib64/rusty-office-red/librusty_office.so
sha256sum "$rpmfile"
