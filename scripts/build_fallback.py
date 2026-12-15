"""Reproduce the Rusty Sans substitute faces from Debian DejaVu Sans 2.37.

Run with Python 3.11+ and fonttools==4.61.1. No Microsoft font file is used.
Vertical line metrics are the public values in @capsizecss/metrics 4.5.0,
entireMetricsCollection/verdana/{regular,700,italic,700italic}. The DejaVu
outlines, glyph advances, hinting and layout features remain unchanged.
"""

from pathlib import Path
import hashlib
import sys
from fontTools.ttLib import TTFont

SOURCES = [
    ("", "Regular", "57f73e11f51999432bf7ab22ce55b6f945d5eca1bf824404cfa9ec2e3718c84e"),
    (
        "-Bold",
        "Bold",
        "a4c5bc453ca281d90ea079e596da7ae0dfeb5777497c29ec254e76d97ff6f890",
    ),
    (
        "-Oblique",
        "Italic",
        "e2f09289f4276309a36b9a93e5a0ac64957ef3eb7158151b243d41f667151ee4",
    ),
    (
        "-BoldOblique",
        "Bold Italic",
        "c35383d5e56add5cc9cdc9f4e4a899f9e540f7c7e49f1901074c2d03af194eff",
    ),
]


def build(root, dest):
    dest.mkdir(parents=True, exist_ok=True)
    for suffix, style, sha in SOURCES:
        path = root / f"DejaVuSans{suffix}.ttf"
        if hashlib.sha256(path.read_bytes()).hexdigest() != sha:
            raise ValueError(f"Unexpected font version in {path}")
        with TTFont(path, recalcTimestamp=False) as font:
            name = font["name"]
            if not suffix:
                (dest / "LICENSE-Rusty-Sans.txt").write_text(
                    name.getDebugName(0).strip()
                    + "\n\n"
                    + "\n".join(
                        line.rstrip()
                        for line in name.getDebugName(13).strip().splitlines()
                    )
                    + "\n",
                    encoding="utf-8",
                )
            family = "Rusty Sans"
            full = family if not suffix else f"{family} {style}"
            ps = "RustySans-" + style.replace(" ", "")
            for number in (1, 2, 3, 4, 5, 6, 16, 17):
                name.removeNames(nameID=number)
            for number, content in (
                (1, family),
                (2, style),
                (3, ps + " 1.0"),
                (4, full),
                (5, "Version 1.0"),
                (6, ps),
                (16, family),
                (17, style),
            ):
                name.setName(content, number, 3, 1, 0x409)
                name.setName(content, number, 1, 0, 0)
            hhea, os2 = font["hhea"], font["OS/2"]
            hhea.ascent = os2.sTypoAscender = os2.usWinAscent = 2059
            hhea.descent = os2.sTypoDescender = -430
            os2.usWinDescent = 430
            hhea.lineGap = os2.sTypoLineGap = 0
            font.save(dest / f"{ps}.ttf")


if __name__ == "__main__":
    build(Path(sys.argv[1]), Path(__file__).resolve().parents[1] / "assets/fonts")
