#!/bin/bash
# Run after packaging/alt104.sh and packaging/bundle.py target/core.
# The build and the installation check both run offline.
set -euo pipefail
image=${QT_BUILD_IMAGE:-office-build}
uid=$(id -u)
gid=$(id -g)
test "$uid" -ne 0
test -x target/optimized/release/rusty-office
mkdir -p target/desktop
docker run --rm --network none --user "$uid:$gid" --cap-drop ALL \
    -e CORE_DIR=/src/target/optimized/release -e HOME=/tmp -e LANG=ru_RU.UTF-8 \
    -v "$PWD:/src:ro" -v "$PWD/target/desktop:/src/target/desktop" -w /src \
    "$image" /bin/bash -euc 'sh desktop/build.sh && sh desktop/test.sh'
sh packaging/desktop-rpm.sh
rpm=$(realpath target/desktop-rpm/RPMS/x86_64/rusty-office-*.rpm)
cid=$(docker run -d --network none -v "$rpm:/tmp/office.rpm:ro" \
    -v "$PWD/packaging/check-desktop.sh:/tmp/verify.sh:ro" "$image" /bin/bash -c 'sleep 300')
trap 'docker rm -f "$cid" >/dev/null' EXIT
docker exec "$cid" rpm -ivh /tmp/office.rpm
docker exec "$cid" rpm -V rusty-office
docker exec --user "$uid:$gid" "$cid" /bin/bash /tmp/verify.sh
docker exec "$cid" rpm -e rusty-office
docker exec "$cid" /bin/bash -euc '
    test ! -x /usr/bin/rusty-office-blue
    test ! -x /usr/bin/rusty-office-green'
