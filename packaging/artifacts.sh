#!/bin/bash
# Stage the two applications, CLI, source, examples and real offscreen screenshots.
set -euo pipefail
version=$(python3 -c 'import tomllib; print(tomllib.load(open("Cargo.toml","rb"))["package"]["version"])')
cli=target/optimized/release/rusty-office
out=$PWD/target/artifacts
mkdir "$out"
git archive --format zip --prefix "Rusty-office-$version/" -o "$out/Rusty-office-$version.zip" HEAD
cp "target/core/Rusty-office-$version-linux-x86_64.tar.gz" target/desktop-rpm/RPMS/x86_64/rusty-office-*.rpm "$out"
cp target/desktop/test-blue/blue.png target/desktop/test-green/green.png "$out"
"$cli" new-word "$out/example-equations.docx" examples/equations.json
"$cli" new-excel "$out/example-orders.xlsx" Заказы
"$cli" edit "$out/example-orders.xlsx" "$out/example-orders.xlsx" examples/excel.json
"$cli" edit "$out/example-orders.xlsx" "$out/example-orders.xlsx" examples/layout.json
"$cli" new-word target/example-draft.docx examples/word.json
"$cli" edit target/example-draft.docx "$out/example-review.docx" examples/review.json
"${PYTHON:-python3}" scripts/chart_fixture.py "$out/example-charts.xlsx" --demo
"$cli" edit target/example-draft.docx "$out/example-tracked.docx" examples/tracked.json
"$cli" edit "$out/example-orders.xlsx" "$out/example-pivot.xlsx" examples/pivot.json
"$cli" edit "$out/example-orders.xlsx" "$out/example-column.xlsx" examples/new-chart.json
cd "$out"
test "$(find . -maxdepth 1 -type f | wc -l)" = 12
sha256sum *.zip *.tar.gz *.rpm *.png *.docx *.xlsx > SHA256SUMS.txt
sha256sum --check SHA256SUMS.txt
