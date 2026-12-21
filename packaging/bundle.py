"""Build a Linux test tarball with dependency and font notices on Debian 13."""

from pathlib import Path
import tempfile
import shutil
import sys
import json
import subprocess
import tarfile
import tomllib
import re

base = Path(__file__).resolve().parents[1]
out = Path(sys.argv[1]).absolute()
out.mkdir(parents=True, exist_ok=True)
version = tomllib.loads((base / "Cargo.toml").read_text())["package"]["version"]
name = f"Rusty-office-{version}-linux-x86_64"
build = Path(sys.argv[2]) if len(sys.argv) > 2 else base / "target/optimized/release"


def normalized(info):
    info.uid = info.gid = 0
    info.uname = info.gname = ""
    info.mode = (
        0o755
        if info.isdir()
        or info.name.rsplit("/", 1)[-1] in ("rusty-office", "librusty_office.so")
        else 0o644
    )
    return info


def run(args):
    return subprocess.check_output(args, cwd=base, text=True).strip()


with tempfile.TemporaryDirectory() as tmp:
    tree = Path(tmp) / name
    notices = tree / "notices"
    fonts = notices / "fonts"
    fonts.mkdir(parents=True)
    for f in (base / "assets/fonts").glob("*"):
        if f.name.startswith(("LICENSE-", "NOTICE-")):
            shutil.copy(f, fonts / f.name)
    metadata = json.loads(
        run(
            [
                "cargo",
                "metadata",
                "--locked",
                "--offline",
                "--format-version",
                "1",
                "--filter-platform",
                "x86_64-unknown-linux-gnu",
            ]
        )
    )
    index = []
    for pkg in metadata["packages"]:
        if pkg["name"] == "rusty-office":
            continue
        key = f"{pkg['name']}-{pkg['version']}"
        index.append(
            f"{key} | {pkg['license']} | https://crates.io/crates/{pkg['name']}/{pkg['version']} | {pkg['repository'] or ''}"
        )
        root = Path(pkg["manifest_path"]).parent
        for f in root.iterdir():
            if f.name.lower().startswith(
                (
                    "license",
                    "notice",
                    "copyright",
                    "copying",
                    "licence",
                    "unlicense",
                    "authors",
                )
            ):
                d = notices / key
                d.mkdir(exist_ok=True)
                if f.is_file():
                    shutil.copy(f, d / f.name)
                elif f.is_dir():
                    shutil.copytree(f, d / f.name)
        if pkg["name"] == "oxml-layout":
            for f in (root / "fonts").iterdir():
                if f.name.startswith(("NOTICE", "LICENSE", "SUBSET-")):
                    shutil.copy(f, fonts / f.name)
    (notices / "DEPENDENCIES.txt").write_text(
        """This build uses the third-party Rust crates listed below. The patched
rdocx-layout source is in vendor/rdocx-layout in the source archive, with
changes described in NOTICE-Rusty-office.md. It is used under MIT.
Source distributions and all corresponding MPL-covered source files are available
from the versioned crates.io links. The list also includes build dependencies and
optional packages from the resolved graph. See Cargo.lock in the source archive
for checksums. Other rdocx / oxml crates are used under Apache-2.0. Bundled fonts
are covered by the notices in fonts/. No rights in the project itself are assigned
by this list.

""" + "\n".join(sorted(index)) + "\n"
    )
    rustdoc = Path(run(["rustc", "--print", "sysroot"])) / "share/doc/rust"
    shutil.copy(rustdoc / "COPYRIGHT-library.html", notices)
    shutil.copytree(rustdoc / "licenses", notices / "licenses")
    if not (fonts / "LICENSE-Carlito").is_file():
        raise ValueError("Missing font license")
    for lic in ("Apache-2.0", "MPL-2.0"):
        shutil.copy("/usr/share/common-licenses/" + lic, notices)
    for f in ("rusty-office", "librusty_office.so"):
        symbols = run(["objdump", "-T", str((build / f).resolve())])
        versions = [
            tuple(map(int, s.split(".")))
            for s in re.findall(r"GLIBC_([0-9.]+)", symbols)
        ]
        if not versions or max(versions) > (2, 32):
            raise ValueError(f"Not an ALT p10 binary: {f}")
        shutil.copy(build / f, tree / f)
    for d in ("docs", "examples", "include"):
        shutil.copytree(base / d, tree / d)
    for f in ("README.md", "Cargo.lock"):
        shutil.copy(base / f, tree / f)
    (tree / "packaging").mkdir()
    shutil.copy(base / "packaging/README.md", tree / "packaging")
    (tree / "tests").mkdir()
    shutil.copy(base / "tests/c_api.c", tree / "tests")
    (tree / "СТАРТ.txt").write_text(f"""Rusty-office {version} для Linux x86-64
Бета-версия для проверки в Альт Рабочая станция 10.4 и совместимых системах.
Это библиотека и консольная программа. Используйте копии документов.

В каталоге с распакованным архивом выполните

./rusty-office --help
mkdir -p demo
./rusty-office new-word demo/report.docx examples/word.json
./rusty-office new-excel demo/orders.xlsx Заказы
./rusty-office edit demo/orders.xlsx demo/orders.xlsx examples/excel.json
./rusty-office versions demo/orders.xlsx
./rusty-office recover demo/orders.xlsx demo/copy.xlsx

Для просмотра XLSX в PDF и PNG нужны LibreOffice и Poppler.
Подробности и ограничения описаны в docs/rendering.md.

Для подключения библиотеки используйте librusty_office.so и заголовок
include/rusty_office.h. Протокол описан в docs/api.md.
В README.md команды сборки относятся к отдельному архиву исходников.
Для этой сборки задайте office=./rusty-office в примерах.

Копии записываются без шифрования рядом с документом в .rusty-office.
Правила восстановления и хранения описаны в docs/recovery.md.
Ограничения перечислены в docs/compatibility.md.
Коммит {run(['git','rev-parse','HEAD'])}
""")
    with tarfile.open(out / (name + ".tar.gz"), "w:gz", compresslevel=5) as arch:
        arch.add(tree, arcname=name, filter=normalized)
