#!/bin/sh
# Run in the source root on x86_64 Linux. Only download the five RPM extents
# needed for the linker and runtime, never the whole 7 GB installation medium.
set -eu
image=alt@sha256:5edc92edf6bc866824427f05834ffff3f815974fc1cd9840e0dda2492d11ce30
iso=https://ftp.altlinux.org/pub/distributions/ALTLinux/p10/images/workstation/x86_64/alt-workstation-10.4-x86_64.iso
dest="$PWD/target/alt104"
mkdir -p "$dest/packages"
check_package() {
    filename="$dest/packages/$1.rpm"
    first=$(($2 * 2048))
    last=$((first + $3 - 1))
    if [ ! -f "$filename" ]; then
        curl --fail --location --retry 2 --max-filesize "$3" --range "$first-$last" "$iso" -o "$filename.part"
        printf '%s  %s\n' "$4" "$filename.part" | sha256sum -c -
        mv "$filename.part" "$filename"
    fi
    printf '%s  %s\n' "$4" "$filename" | sha256sum -c -
}
check_package glibc-2.32-alt5.p10.3.x86_64 857073 43131 77b45bf21358f52532475ba1c328e5696d3b7d83033bbd104182cd44f21bf2dd
check_package glibc-core-2.32-alt5.p10.3.x86_64 857095 1422358 0825fb1982ea1aa7cd99ae08f132c84cd53acccf235191a1558bc501519cdb4d
check_package glibc-devel-2.32-alt5.p10.3.x86_64 857790 457602 f8e86c29b381185b4eebbed48e4fa8d7e9e4792cd805ceb2974e1a4f75f93819
check_package glibc-pthread-2.32-alt5.p10.3.x86_64 866260 117876 2d2967d4ef7744a1600aaed87dcba3e56de3787048ce71881755b0646ac0269c
check_package libgcc1-10.3.1-alt2.x86_64 1151436 70431 7ba11b9618da540416733c0fc0abf88addd83e410545c74b3663b2ddc6ab2ee9
if [ ! -f "$dest/sysroot/.complete" ]; then
    root=$(mktemp -d "$dest/unpack.XXXXXX")
    docker run --rm --network none --read-only --cap-drop ALL --user "$(id -u):$(id -g)" \
        -v "$dest/packages:/packages:ro" -v "$root:/out" -w /out "$image" \
        /bin/bash -euo pipefail -c 'for f in /packages/glibc-*.rpm /packages/libgcc1-*.rpm; do rpm2cpio "$f" | cpio --no-absolute-filenames -idm; done'
    test -f "$root/lib64/ld-linux-x86-64.so.2"
    test -f "$root/usr/lib64/Scrt1.o"
    touch "$root/.complete"
    mv -T "$root" "$dest/sysroot"
fi
export RUSTY_ALT_SYSROOT="$dest/sysroot"
export RUSTC_WORKSPACE_WRAPPER="$PWD/packaging/rustc-alt"
build=${CARGO_TARGET_DIR:-target/optimized}
cargo build --locked --release --target-dir "$build" --lib --bins
for file in "$build/release/rusty-office" "$build/release/librusty_office.so"; do
    max=$(objdump -T "$file" | grep -oE 'GLIBC_[0-9.]+' | sort -Vu | tail -1)
    echo "$file: $max"
    test -n "$max"
    test "$(printf '%s\n' "$max" GLIBC_2.32 | sort -V | tail -1)" = GLIBC_2.32
    "$RUSTY_ALT_SYSROOT/lib64/ld-linux-x86-64.so.2" --library-path "$RUSTY_ALT_SYSROOT/lib64" --list "$file"
done
ALT_IMAGE="$image" CC="$PWD/packaging/alt-cc" sh scripts/alt_smoke.sh "$build/release"
