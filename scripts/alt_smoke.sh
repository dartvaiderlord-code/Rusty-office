#!/bin/sh
# Run from the project root on Linux x86-64, with a matching CLI and library.
set -eu
build=$(realpath "${1:-target/release}")
image=${ALT_IMAGE:-alt@sha256:4c76520bb4935edf624dde76d5e670d54f40938323b185c4c7270881b71fd8ea}
probe=$(mktemp -d)
trap 'rm -f "$probe/c_api"; rmdir "$probe"' EXIT
"${CC:-cc}" -std=c11 -Wall -Werror -Iinclude tests/c_api.c -L"$build" -lrusty_office -o "$probe/c_api"

set --
if [ -n "${RUSTY_ALT_SYSROOT:-}" ]; then
    set -- -v "$RUSTY_ALT_SYSROOT/lib64:/ws104:ro"
fi
docker run "$@" --rm -i --network none --read-only --cap-drop ALL \
    --security-opt no-new-privileges --user "$(id -u):$(id -g)" \
    --tmpfs /tmp:rw,noexec,nosuid,nodev,size=128m --env HOME=/tmp \
    -v "$build/rusty-office:/app/office:ro" \
    -v "$build/librusty_office.so:/app/librusty_office.so:ro" \
    -v "$probe/c_api:/app/c_api:ro" -v "$PWD/examples:/examples:ro" \
    "$image" /bin/sh -eu <<'CHECK'
cat /etc/os-release
run_program() {
    if [ -e /ws104/ld-linux-x86-64.so.2 ]; then
        /ws104/ld-linux-x86-64.so.2 --library-path /ws104:/app "$@"
    else
        LD_LIBRARY_PATH=/app "$@"
    fi
}
run_program /app/c_api
cd /tmp
run_program /app/office new-word meeting.docx /examples/word.json
echo '{"format":"pdf"}' | run_program /app/office export meeting.docx - > meeting.pdf
test "$(head -c5 meeting.pdf)" = '%PDF-'
run_program /app/office new-excel sales.xlsx Заказы
run_program /app/office edit sales.xlsx sales.xlsx /examples/excel.json
run_program /app/office edit sales.xlsx sales.xlsx /examples/layout.json
result=$(echo '{"op":"range","sheet":"Заказы","at":"D4","rows":1,"columns":1}' | run_program /app/office query sales.xlsx -)
echo "$result"
case "$result" in *'"value":6360'*) ;; *) exit 1 ;; esac
for file in meeting.docx sales.xlsx; do
    initial=$(sha256sum "$file")
    rm "$file"
    run_program /app/office recover "$file" "$file"
    test "$initial" = "$(sha256sum "$file")"
    run_program /app/office info "$file"
done
echo 'ALT Linux smoke test OK'
CHECK
