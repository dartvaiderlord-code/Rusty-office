"""Mirror just the archives selected by apt-rpm for the p10 build image."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import re
import shlex
import shutil
from urllib.request import urlopen

dest = Path("/archives")
dest.mkdir()
prefix = "http://mirror.yandex.ru/altlinux/"
mirrors = ("https://mirror.yandex.ru/altlinux/",
           "https://ftp.altlinux.org/pub/distributions/ALTLinux/")


def download(line):
    url, local, size, *_ = shlex.split(line)
    assert url.startswith(prefix) and "/" not in local and local.endswith(".rpm"), line
    relative = url[len(prefix):]
    assert re.fullmatch(r"p10/branch/(x86_64|noarch)/RPMS.classic/[^/]+\.rpm", relative)
    for mirror in mirrors:
        try:
            with urlopen(mirror + relative, timeout=60) as response, (dest / local).open("wb") as target:
                shutil.copyfileobj(response, target)
            if (dest / local).stat().st_size != int(size):
                raise ValueError(f"Bad size for {local}")
            return
        except (OSError, ValueError) as error:
            print(local, error, flush=True)
    raise RuntimeError(f"Missing RPM for {local}")


jobs = [line for line in Path("/uris").read_text().splitlines() if prefix in line and ".rpm" in line]
assert jobs
with ThreadPoolExecutor(max_workers=8) as pool:
    list(pool.map(download, jobs))
