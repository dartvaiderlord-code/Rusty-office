"""Measure pagination of unique five-token phrases shared by several PDFs.

Each overlapping phrase is counted at most once and must occur exactly
once in *each* file. This is a placement diagnostic on comparable text.
It cannot measure missing content, whole-document accuracy or image fidelity.
No document text is included in the output.
"""

import argparse
from collections import Counter, deque
import hashlib
import json
from pathlib import Path
import re
import unicodedata

import fitz


def positions(path):
    unique = {}
    seen = set()
    with fitz.open(path) as pdf:
        if not len(pdf):
            raise ValueError("Empty PDF")
        for page in pdf:
            # Work within an individual page in PDF extraction order. Joining
            # lines lets us compare text even when the line breaks change.
            window = deque(maxlen=5)
            for word in re.findall(
                r"\w+", unicodedata.normalize("NFC", page.get_text())
            ):
                window.append(word)
                if len(window) < window.maxlen:
                    continue
                key = tuple(window)
                if key in seen:
                    unique.pop(key, None)
                else:
                    unique[key] = page.number + 1
                    seen.add(key)
        with path.open("rb") as f:
            metadata = {
                "sha256": hashlib.file_digest(f, "sha256").hexdigest(),
                "pages": len(pdf),
                "unique_phrases": len(unique),
            }
    return unique, metadata


def compare(reference, candidates):
    base, ref_info = positions(reference)
    results = [positions(path) for path in candidates]
    common = set(base)
    for index, _ in results:
        common.intersection_update(index)
    if not common:
        raise ValueError("No comparable phrases")
    output = []
    for index, info in results:
        shifts = Counter(index[key] - base[key] for key in common)
        output.append(
            {
                **info,
                "same_page": shifts[0],
                "shift_in_pages": dict(sorted(shifts.items())),
            }
        )
    return {
        "pymupdf": fitz.VersionBind,
        "reference": ref_info,
        "common_unique_phrases": len(common),
        "represented_reference_pages": len({base[key] for key in common}),
        "candidates": output,
    }


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("reference", type=Path)
    parser.add_argument("candidates", type=Path, nargs="+")
    args = parser.parse_args()
    print(json.dumps(compare(args.reference, args.candidates), indent=2))
