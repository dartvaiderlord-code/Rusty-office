#!/bin/sh
set -eu
file=$(realpath "$1")
docker run --rm --network none -i -v "$file:/tmp/rusty-office.rpm:ro" \
    alt@sha256:5edc92edf6bc866824427f05834ffff3f815974fc1cd9840e0dda2492d11ce30 /bin/sh -eu <<'CHECK'
rpm -ivh /tmp/rusty-office.rpm
rpm -q rusty-office
rpm -V rusty-office
cd /tmp
samples=/usr/share/doc/rusty-office/examples
rusty-office new-word report.docx "$samples/word.json"
echo '{"format":"pdf"}' | rusty-office export report.docx - > report.pdf
test "$(head -c5 report.pdf)" = '%PDF-'
rusty-office new-excel book.xlsx Заказы
rusty-office edit book.xlsx book.xlsx "$samples/excel.json"
initial=$(sha256sum book.xlsx)
rm book.xlsx
rusty-office recover book.xlsx book.xlsx
test "$initial" = "$(sha256sum book.xlsx)"
test -r /usr/lib64/librusty_office.so
test -r /usr/include/rusty_office.h
rpm -e rusty-office
test ! -e /usr/bin/rusty-office
test ! -e /usr/lib64/librusty_office.so
test "$(sha256sum book.xlsx)" = "$initial"
echo 'RPM install, use and removal OK'
CHECK
