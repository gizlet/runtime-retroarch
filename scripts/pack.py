#!/usr/bin/env python3
"""Packages a staged Schema 3 runtime directory into <dist>/<id>-<version>-<target>-<tier>.gzl."""

import hashlib
import json
from pathlib import Path
import struct
import sys
import zipfile


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as source:
        while True:
            chunk = source.read(1 << 20)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def verify_aarch64_elf(path: Path) -> None:
    data = path.read_bytes()[:64]
    if len(data) < 20 or data[:4] != b"\x7fELF":
        sys.exit(f"{path} is not an ELF executable")
    e_type, e_machine = struct.unpack_from("<HH", data, 16)
    if e_type not in (2, 3) or e_machine != 183:
        sys.exit(f"{path} is not an AArch64 ELF executable (type={e_type}, machine={e_machine})")


def main() -> None:
    if len(sys.argv) != 3:
        sys.exit(f"usage: {sys.argv[0]} STAGE_DIR DIST_DIR")

    app, dist = (Path(arg) for arg in sys.argv[1:])
    manifest = json.loads((app / "manifest.json").read_text(encoding="utf-8"))
    if manifest.get("schema") != 3 or manifest.get("kind") != "runtime":
        sys.exit(f"{app}: expected schema 3 kind 'runtime' manifest")

    rootfs_rel = manifest.get("rootfs")
    if not rootfs_rel or not (app / rootfs_rel).is_file():
        sys.exit(f"{app}: missing rootfs {rootfs_rel!r}")
    with (app / rootfs_rel).open("rb") as fh:
        if fh.read(4) != b"hsqs":
            sys.exit(f"{app}: {rootfs_rel} is not a SquashFS image")

    entry_rel = manifest.get("entry")
    if not entry_rel or not (app / entry_rel).is_file():
        sys.exit(f"{app}: missing entry {entry_rel!r}")
    verify_aarch64_elf(app / entry_rel)

    dist.mkdir(parents=True, exist_ok=True)
    output = dist / "{id}-{version}-{target}-{tier}.gzl".format(**manifest)
    checksums = []
    with zipfile.ZipFile(output, "w", zipfile.ZIP_STORED, allowZip64=False) as archive:
        for path in sorted(app.rglob("*")):
            if not path.is_file() or path.name == "CHECKSUMS":
                continue
            if path.is_symlink():
                sys.exit(f"{app}: symlinks are not allowed in .gzl packages ({path})")
            relative = path.relative_to(app).as_posix()
            checksums.append(f"{sha256_file(path)}  {relative}\n")
            data = path.read_bytes()
            info = zipfile.ZipInfo(relative, date_time=(1980, 1, 1, 0, 0, 0))
            mode = 0o100755 if (path.stat().st_mode & 0o111) else 0o100644
            info.external_attr = (mode & 0xFFFF) << 16
            info.create_system = 3
            archive.writestr(info, data, compress_type=zipfile.ZIP_STORED)

        chk_bytes = "".join(checksums).encode("utf-8")
        chk_info = zipfile.ZipInfo("CHECKSUMS", date_time=(1980, 1, 1, 0, 0, 0))
        chk_info.external_attr = (0o100644 & 0xFFFF) << 16
        chk_info.create_system = 3
        archive.writestr(chk_info, chk_bytes, compress_type=zipfile.ZIP_STORED)


if __name__ == "__main__":
    main()
