"""Fetch the optional public Apache POI interoperability corpus for local tests."""
import hashlib
import argparse
import json
from pathlib import Path
from urllib.request import urlopen

REVISION = "7e0013ff6b937e25a20b7e197a4434832b675f75"
BASE = f"https://raw.githubusercontent.com/apache/poi/{REVISION}/test-data/"
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("dest", type=Path)
options = parser.add_mutually_exclusive_group()
options.add_argument("--layout", action="store_true", help="Extra Word and Excel layout samples")
options.add_argument("--legacy", action="store_true", help="DOC, XLS and XLSB samples")
args = parser.parse_args()
dest = args.dest
dest.mkdir(exist_ok=True, parents=True)
manifest = Path(__file__).with_name("legacy.json" if args.legacy else "layout.json" if args.layout else "poi.json")
for path, digest in json.loads(manifest.read_text()).items():
    target = dest / Path(path).name
    if target.exists():
        data = target.read_bytes()
    else:
        with urlopen(BASE + path, timeout=30) as response:
            data = response.read(2 << 20)
    if hashlib.sha256(data).hexdigest() != digest:
        raise ValueError(f"Unexpected data for {path}")
    if not target.exists():
        target.write_bytes(data)
    print(path, "OK")
