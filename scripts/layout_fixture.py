"""Generate a two-page interoperability sample with a synthetic editor screenshot."""
import base64
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def generate(binary, output, illustration):
    def command(*args, body):
        subprocess.run([binary, *args, "-"], input=json.dumps(body).encode(),
                       check=True, stdout=subprocess.DEVNULL, timeout=60)

    heading = dict(bold=True, family="Liberation Serif", points=22, color="174860")
    edits = [
        dict(op="page", width_mm=210, height_mm=297, margin_mm=20),
        dict(op="paragraph", text="Наблюдения на станции", align="center", font=heading),
        dict(op="paragraph", text=""),
        dict(op="paragraph", text="Серия А\t12 измерений", font=dict(points=14)),
        dict(op="paragraph", text="Δt = 3 с     •     −5 °C     •     45°     •     α ≤ β", align="center"),
        dict(op="paragraph", text="Средняя скорость    ", align="center"),
        dict(op="equation", paragraph=4, latex=r"v=\frac{s_{2}-s_{1}}{t_{2}-t_{1}}"),
        dict(op="paragraph", text="Данные измерений", new_page=True, font=heading, align="center"),
        dict(op="table", rows=[["Параметр", "Значение"], ["Расстояние", "120 м"], ["Время", "15 с"]]),
        dict(op="paragraph", text="Пример оформления таблиц в Blue", align="center",
             font=dict(points=12, italic=True)),
        dict(op="paragraph", text="", align="center"),
    ]
    formatting = json.loads((ROOT / "examples/word-table-properties.json").read_text())["edits"]
    formatting.extend([
        dict(op="patch_paragraph_layout", paragraph=1, layout=dict(mark=dict(points=24))),
        dict(op="patch_paragraph_layout", paragraph=2, layout=dict(
            tabs=[dict(align="right", position_pt=440)], line=dict(exact_pt=24))),
        dict(op="patch_paragraph_layout", paragraph=3, layout=dict(line=dict(minimum_pt=24))),
        dict(op="patch_format", paragraph=0, **{"from": edits[1]["text"]}, format=dict(before_pt=96)),
    ])
    png = illustration.read_bytes()
    width, height = struct.unpack(">II", png[16:24])
    with tempfile.TemporaryDirectory() as tmp:
        first, second = Path(tmp) / "base.docx", Path(tmp) / "layout.docx"
        command("new-word", first, body=dict(op="word", edits=edits))
        command("edit", first, second, body=dict(op="word", edits=formatting))
        command("edit", second, output, body=dict(op="insert_pictures", pictures=[
            dict(paragraph=7, run=0, png=base64.b64encode(png).decode(),
                 width_px=550, height_px=round(550*height/width))
        ]))


if __name__ == "__main__":
    generate(*map(Path, sys.argv[1:]))
