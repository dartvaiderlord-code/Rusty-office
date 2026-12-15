"""Compare two local print outputs without aligning, cropping or rescaling pages.

Uses identical RGB rendering parameters on both documents. Matching white
backgrounds do not count as foreground overlap. No proprietary files leave
the machine. Requires pymupdf and numpy.
"""

import argparse
import hashlib
import json
from pathlib import Path

import fitz
import numpy as np


def sha(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def rgb(page, dpi):
    if page.rect.get_area() * (dpi / 72) ** 2 > 32_000_000:
        raise ValueError(f"Oversized page {page.number + 1}")
    pix = page.get_pixmap(dpi=dpi, colorspace=fitz.csRGB, alpha=False, annots=True)
    return np.frombuffer(pix.samples, dtype=np.uint8).reshape(
        (pix.height, pix.width, 3)
    )


def compare(reference, candidate, dpi):
    with fitz.open(reference) as a, fitz.open(candidate) as b:
        if not len(a) or not len(b):
            raise ValueError("Both inputs must have at least one page")
        rows = []
        matches = 0
        for index in range(max(len(a), len(b))):
            row = {"page": index + 1}
            rows.append(row)
            if index >= min(len(a), len(b)):
                row["status"] = "missing" if index >= len(b) else "extra"
                continue
            left, right = a[index], b[index]
            if left.rect != right.rect or left.rotation != right.rotation:
                row.update(
                    status="geometry",
                    reference_rect=list(left.rect),
                    candidate_rect=list(right.rect),
                )
                continue
            src, dst = rgb(left, dpi), rgb(right, dpi)
            diff = int(np.count_nonzero(np.any(src != dst, axis=-1)))
            ink_a = np.min(src, axis=-1) < 245
            ink_b = np.min(dst, axis=-1) < 245
            union = int(np.count_nonzero(ink_a | ink_b))
            shared = int(np.count_nonzero(ink_a & ink_b))
            matches += int(diff == 0)
            row.update(
                status="different" if diff else "identical",
                different_pixels=diff,
                foreground_iou=shared / union if union else None,
            )
        return {
            "dpi": dpi,
            "pymupdf": fitz.VersionBind,
            "reference_sha256": sha(reference),
            "candidate_sha256": sha(candidate),
            "reference_pages": len(a),
            "candidate_pages": len(b),
            "identical_pages": matches,
            "exact": matches == len(rows),
            "pages": rows,
        }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("reference", type=Path)
    parser.add_argument("candidate", type=Path)
    parser.add_argument("--dpi", type=int, default=96)
    parser.add_argument("--report", type=Path)
    args = parser.parse_args()
    if not 24 <= args.dpi <= 300:
        parser.error("DPI must be between 24 and 300")
    data = compare(args.reference, args.candidate, args.dpi)
    if args.report:
        with args.report.open("x", encoding="utf-8") as out:
            json.dump(data, out, indent=2)
        del data["pages"]
    print(json.dumps(data, indent=2))
    raise SystemExit(0 if data["exact"] else 1)


if __name__ == "__main__":
    main()
