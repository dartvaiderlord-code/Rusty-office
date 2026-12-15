"""Fetch the optional public Apache POI interoperability corpus for local tests."""
import hashlib
import json
from pathlib import Path
import sys
from urllib.request import urlopen

REVISION = "7e0013ff6b937e25a20b7e197a4434832b675f75"
BASE = f"https://raw.githubusercontent.com/apache/poi/{REVISION}/test-data/"
dest = Path(sys.argv[1])
dest.mkdir(exist_ok=True, parents=True)
for path, digest in json.loads(Path(__file__).with_name("poi.json").read_text()).items():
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
