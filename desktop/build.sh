#!/bin/sh
# Run from the repository root. Out of tree, one build directory per editor.
set -eu
core=$(realpath "${CORE_DIR:-target/release}")
test -r "$core/librusty_office.so"
root=$PWD
for app in blue green; do
    test -f "desktop/$app/$app.pro" || continue
    mkdir -p "target/desktop/$app"
    (
        cd "target/desktop/$app"
        "${QMAKE:-qmake-qt5}" "$root/desktop/$app/$app.pro" "CORE_DIR=$core" CONFIG+=release
        make -j"${JOBS:-3}"
    )
done
