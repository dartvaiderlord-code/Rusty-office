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
cp target/desktop/test-blue/{blue-picture,blue-table,blue-context,blue-colors}.png "$out"
cp target/desktop/test-green/{green-functions,green-picture,green-table,green-complete}.png "$out"
"$cli" edit target/example-draft.docx "$out/example-table.docx" examples/word-table-properties.json
"$cli" edit "$out/example-orders.xlsx" target/example-banded.xlsx examples/table-style.json
"$cli" edit target/example-banded.xlsx target/example-bordered.xlsx examples/borders.json
python3 - "$out/green-table.png" <<'PYTHON' | "$cli" edit target/example-bordered.xlsx "$out/example-pictures.xlsx" -
from pathlib import Path
import base64, json, struct, sys
png = Path(sys.argv[1]).read_bytes()
width, height = struct.unpack(">II", png[16:24])
print(json.dumps({"op":"edit_sheet_picture", "sheet":"Заказы", "picture":{
    "action":"insert", "at":"A7", "width_px":560, "height_px":round(height*560/width),
    "alt":"Оформление диапазона в Green по Ctrl+T", "png":base64.b64encode(png).decode("ascii")}}))
PYTHON
cp target/desktop/test-blue/{blue-properties,blue-borders,blue-cells,blue-table-result,blue-table-drag,blue-keys,blue-margins,blue-picture-handles,blue-picture-size,blue-picture-move}.png "$out"
cp target/desktop/test-green/{green-borders,green-borders-sheet,green-split,green-unique,green-keys,green-margins}.png "$out"
cp target/desktop/test-blue/{blue-ruler,blue-word-tables,blue-layout-ribbon,blue-view-ribbon}.png "$out"
cp target/desktop/test-green/{green-excel-table,green-excel-sheet,green-fill-left}.png "$out"
python3 scripts/layout_fixture.py "$cli" "$out/example-layout.docx" "$out/blue-word-tables.png"
cp tests/fixtures/native-table.xlsx "$out/example-excel-table.xlsx"
cd "$out"
test "$(find . -maxdepth 1 -type f | wc -l)" = 47
sha256sum *.zip *.tar.gz *.rpm *.png *.docx *.xlsx > SHA256SUMS.txt
sha256sum --check SHA256SUMS.txt
