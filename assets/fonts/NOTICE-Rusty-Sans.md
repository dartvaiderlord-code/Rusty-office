# Rusty Sans 1.0

These four renamed faces are derived from DejaVu Sans 2.37, including
the original glyph outlines and horizontal advances. The vertical metrics
were adjusted to approximate the line box of Verdana, using published
ascent, descent and line gap values from [Capsize metrics 4.5.0](https://www.npmjs.com/package/@capsizecss/metrics/v/4.5.0).
No Microsoft fonts are included. See LICENSE-Rusty-Sans.txt and
LICENSE-Capsize.txt in this directory.

The generated TTF files are included for offline and cross-platform builds.
To reproduce them with Python 3.11+ and fonttools 4.61.1, run the following
command from the repository root on Debian 13 with fonts-dejavu-core and
fonts-dejavu-extra installed. The generator verifies each input hash.

```sh
python3 scripts/build_fallback.py /usr/share/fonts/truetype/dejavu
```
