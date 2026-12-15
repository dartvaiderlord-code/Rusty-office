#!/bin/sh
# Non-interactive checks, separate objects from release builds.
set -eu
root=$PWD
export LD_LIBRARY_PATH=$(realpath "${CORE_DIR:-target/release}")
export QT_QPA_PLATFORM=offscreen
export QT_SCALE_FACTOR=1
for app in blue green; do
    test -f "desktop/$app/$app.pro" || continue
    test -z "${1:-}" || test "$1" = "$app" || continue
    mkdir -p "target/desktop/test-$app"
    (
        cd "target/desktop/test-$app"
        "${QMAKE:-qmake-qt5}" "$root/desktop/$app/$app.pro" "CORE_DIR=$LD_LIBRARY_PATH" CONFIG+=office_test
        make -j"${JOBS:-3}"
        export XDG_CONFIG_HOME=$PWD/settings
        timeout 40 "./rusty-office-$app" "$root/examples"
    )
done
