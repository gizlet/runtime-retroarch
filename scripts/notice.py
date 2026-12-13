#!/usr/bin/env python3
"""Writes NOTICE.md for io.gizlet.runtime-retroarch from sources.lock.json and runtime docs.

Usage: notice.py SOURCES_LOCK DOC_DIR VERSION OUTPUT_MD
"""

import json
from pathlib import Path
import re
import sys


def licenses(doc_dir: Path, package: str) -> str:
    copyright_file = doc_dir / package / "copyright"
    if not copyright_file.is_file():
        return ""
    found = []
    text = copyright_file.read_text(encoding="utf-8", errors="replace")
    for match in re.finditer(r"^License:\s*(\S.*)$", text, re.M):
        name = match.group(1).strip()
        if name not in found:
            found.append(name)
    return ", ".join(found[:6])


def main() -> None:
    if len(sys.argv) != 5:
        sys.exit(f"usage: {sys.argv[0]} SOURCES_LOCK DOC_DIR VERSION OUTPUT_MD")

    sources_lock_path, doc_dir, version, output = (
        Path(sys.argv[1]), Path(sys.argv[2]), sys.argv[3], Path(sys.argv[4])
    )
    lock = json.loads(sources_lock_path.read_text(encoding="utf-8"))
    snapshot = lock["snapshot"]
    sources = lock["sources"]
    release = f"https://github.com/gizlet/runtime-retroarch/releases/tag/v{version}"

    installed = sorted(p.name for p in doc_dir.iterdir() if p.is_dir()) if doc_dir.is_dir() else []
    lines = [
        f"# RetroArch Runtime {version} for Gizlet OS: notices",
        "",
        "This Schema 3 `kind = \"runtime\"` package contains RetroArch 1.22.2, built from Debian",
        "`forky` source (`retroarch`), free libretro cores (`nestopia`, `mgba`, `gambatte`,",
        "`bsnes_mercury_performance`, `mednafen_pce_fast`, `mednafen_wswan`), and non-Runtime-1",
        f"Debian packages from https://snapshot.debian.org/archive/debian/{snapshot}/.",
        "It reuses Gizlet OS Runtime 1 (`libc6`, Mesa, ALSA, `libudev1`, `zlib1g`, `libzstd1`, `libflac14`, `libfreetype6`, `libpng16-16t64`)",
        "and contains no games, BIOS/firmware files, or game artwork.",
        "",
        "RetroArch is free software under the GNU General Public License, version 3 or later.",
        "Each libretro core and runtime library keeps its own license; the full copyright and license",
        "text of every included package is stored inside `runtime.sqfs` under",
        "`/usr/share/doc/<package>/copyright`, and RetroArch's own is under `/usr/share/doc/retroarch/`.",
        "The Gizlet `bin/launch` runner and packaging scripts are licensed under the MIT License.",
        "",
        "## Corresponding source",
        "",
        f"The complete corresponding source is attached to {release} as",
        f"`io.gizlet.runtime-retroarch-{version}-source.tar`: every Debian source package listed",
        "below (including `retroarch`, all shipped cores and libraries, and `glibc` for static",
        "`bin/launch`) together with this repository's packaging scripts, C runner sources, and",
        "Bazel/Debian lockfiles.",
        "",
        "| Source package | Version |",
        "| --- | --- |",
    ]
    for src in sources:
        lines.append(f"| {src['name']} | {src['version']} |")

    lines += [
        "",
        "## Installed packages and their licenses",
        "",
        "| Package | Licenses (from its copyright file) |",
        "| --- | --- |",
    ]
    for pkg in installed:
        lines.append(f"| {pkg} | {licenses(doc_dir, pkg) or 'see its copyright file'} |")

    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text("\n".join(lines) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
