#!/bin/bash
# Run as an ordinary user in an isolated ALT test system with Xvfb, gio and xdotool.
set -euo pipefail
rpm -V rusty-office-red
work=$(mktemp -d)
export HOME="$work" XDG_CACHE_HOME="$work/cache" XDG_CONFIG_HOME="$work/config"
export XDG_RUNTIME_DIR="$work/runtime" TMPDIR="$work/tmp" LANG=ru_RU.UTF-8
export DISPLAY=:92
mkdir -p "$XDG_RUNTIME_DIR" "$TMPDIR" "$work/files" "$XDG_CONFIG_HOME/Rusty Office"
chmod 700 "$XDG_RUNTIME_DIR"
cp target/red-core/example-equations.docx "$work/files/Word test.docx"
cp target/red-core/example-orders.xlsx "$work/files/Excel test.xlsx"
cd "$work"
sha256sum files/* >original.sha256
chmod 444 files/*
Xvfb "$DISPLAY" -screen 0 1280x820x24 -nolisten tcp >x.log 2>&1 &
server=$!
trap 'kill "$server" 2>/dev/null || true; rm -rf "$work"' EXIT
sleep 1
kill -0 "$server"
rusty-office-red --version
open_document() {
    local id pid ready=0
    gio launch /usr/share/applications/rusty-office-red.desktop "$work/files/$1"
    for _ in {1..100}; do
        if id=$(xdotool search --onlyvisible --name "$1.*Red" | head -1) && test -n "$id"; then break; fi
        sleep 0.1
    done
    test -n "$id"
    pid=$(xdotool getwindowpid "$id")
    xdotool windowfocus "$id"
    # The PDF export dialog is only available after a successful conversion.
    for _ in {1..80}; do
        xdotool key ctrl+s
        sleep 0.2
        if xdotool search --onlyvisible --pid "$pid" | grep -vx "$id" >/dev/null; then ready=1; break; fi
    done
    test "$ready" = 1
    grep VmRSS "/proc/$pid/status"
    xdotool key Escape
    sleep 0.2
    xdotool windowfocus "$id" key ctrl+f Escape ctrl+w
    for _ in {1..60}; do
        if ! xdotool getwindowname "$id" >/dev/null 2>&1; then echo "$1 OK"; return; fi
        sleep 0.1
    done
    return 1
}
open_document "Word test.docx"
open_document "Excel test.xlsx"
cat >viewer <<'VIEWER'
#!/bin/sh
head -c5 "$1" > "$HOME/signature"
printf '%s' "$1" > "$HOME/path"
sleep 1.2
VIEWER
chmod 700 viewer
printf '[General]\ndestination=2\nviewer=%s/viewer\n' "$work" >"$XDG_CONFIG_HOME/Rusty Office/Red.conf"
timeout 20 rusty-office-red "files/Word test.docx"
test "$(cat signature)" = '%PDF-'
test ! -e "$(cat path)"
test ! -e "$XDG_CACHE_HOME/Rusty Office/Red/pdf"
test "$(find files -mindepth 1 | wc -l)" = 2
test -z "$(find "$TMPDIR" -iname '*.pdf' -print -quit)"
sha256sum --check original.sha256
echo "Red RPM smoke test OK"
