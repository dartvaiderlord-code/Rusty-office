#!/bin/sh
# From the repository root, on ALT p10 with Qt 5.15 and libpoppler-qt5-devel.
set -eu
root=$PWD
core=${CORE_DIR:-"$root/target/red-core/Rusty-office-0.1.0-alpha.7-linux-x86_64"}
core=$(realpath "$core")
dir="$root/target/red"
mkdir -p "$dir"
cd "$dir"
install -m755 "$core/librusty_office.so" .
qmake-qt5 "$root/desktop/red/red.pro" CONFIG+=release
make -j"${JOBS:-3}"
if [ "${1:-}" = test ]; then
    mkdir -p test
    cd test
    ln -sf ../librusty_office.so .
    qmake-qt5 "$root/desktop/red/red.pro" CONFIG+=red_test
    make -j"${JOBS:-3}"
    "$core/rusty-office" new-word "$dir/test/pages.docx" "$root/examples/pages.json"
    export QT_QPA_PLATFORM=offscreen
    timeout 120 ./rusty-office-red "$root/target/red-core"
fi
