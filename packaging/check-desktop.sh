#!/bin/bash
# Run as a regular user inside an isolated test system with Xvfb and xdotool.
set -euo pipefail
test "$(id -u)" -ne 0
work=$(mktemp -d)
export HOME=$work LANG=ru_RU.UTF-8
export DISPLAY=:93
cd "$work"
Xvfb "$DISPLAY" -screen 0 1366x850x24 -nolisten tcp >x.log 2>&1 &
server=$!
trap 'kill "$server" 2>/dev/null || true; rm -rf "$work"' EXIT
sleep 1
kill -0 "$server"
samples=/usr/share/doc/rusty-office/examples
rusty-office new-word report.docx "$samples/word.json"
rusty-office new-excel orders.xlsx Заказы
rusty-office edit orders.xlsx orders.xlsx "$samples/excel.json"
check_window() {
    start=$(date +%s%3N)
    "$1" "$2" >"$1.log" 2>&1 &
    pid=$!
    for _ in {1..100}; do
        if id=$(xdotool search --all --onlyvisible --pid "$pid" --name "Rusty Office" | head -1) && test -n "$id"; then
            echo "$1 mapped after $(($(date +%s%3N)-start)) ms"
            sleep 0.6
            grep VmRSS "/proc/$pid/status"
            xdotool windowfocus "$id"
            xdotool key ctrl+F1 ctrl+F1 ctrl+w
            for _ in {1..60}; do
                if ! kill -0 "$pid" 2>/dev/null; then wait "$pid"; return 0; fi
                sleep 0.1
            done
            break
        fi
        sleep 0.1
    done
    cat "$1.log"
    kill "$pid" 2>/dev/null || true
    return 1
}
check_window rusty-office-blue report.docx
check_window rusty-office-green orders.xlsx
echo "Desktop smoke test OK"
