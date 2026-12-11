#!/usr/bin/env python3
"""Collects SHA-256 verified corresponding Debian sources and packaging files into *-source.tar.

Usage: sources.py SOURCES_LOCK VERSION OUTPUT_TAR
"""

from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
from pathlib import Path
import shutil
import sys
import tarfile
import time
from urllib.request import Request, urlopen

SNAPSHOT_URL = "https://snapshot.debian.org/archive/debian/{snapshot}/{path}"
EXCLUDE_TOP = {".git", ".cache", "dist", "target", "build", "__pycache__"}


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while True:
            chunk = f.read(1 << 20)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def fetch_verified(url: str, checksum: str, dest: Path) -> Path:
    dest.parent.mkdir(parents=True, exist_ok=True)
    if dest.is_file() and sha256_file(dest) == checksum:
        return dest
    tmp = dest.with_suffix(dest.suffix + ".part")
    last_err = None
    for attempt in range(4):
        try:
            req = Request(url, headers={"User-Agent": "gizlet-runtime-retroarch-sources/1.0"})
            with urlopen(req, timeout=180) as response, tmp.open("wb") as stream:
                shutil.copyfileobj(response, stream)
            if sha256_file(tmp) != checksum:
                tmp.unlink(missing_ok=True)
                raise ValueError(f"Checksum mismatch for {dest.name}")
            tmp.replace(dest)
            return dest
        except Exception as exc:
            tmp.unlink(missing_ok=True)
            last_err = exc
            if attempt < 3:
                time.sleep(2 * (attempt + 1))
    raise RuntimeError(f"Failed fetching {url}: {last_err}")


def should_include_packaging(rel: Path) -> bool:
    parts = rel.parts
    if not parts:
        return False
    if parts[0] in EXCLUDE_TOP or parts[0].startswith("bazel-"):
        return False
    if any(p == "__pycache__" for p in parts):
        return False
    if rel.suffix in (".gzl", ".sqfs"):
        return False
    return True


def main() -> None:
    if len(sys.argv) != 4:
        sys.exit(f"usage: {sys.argv[0]} SOURCES_LOCK VERSION OUTPUT_TAR")

    lock_path = Path(sys.argv[1])
    version = sys.argv[2]
    output_tar = Path(sys.argv[3])
    project = Path(__file__).resolve().parent.parent
    cache_dir = project / ".cache" / "sources"

    lock = json.loads(lock_path.read_text(encoding="utf-8"))
    snapshot = lock["snapshot"]
    tasks = []
    sources_list_lines = []
    for src in lock["sources"]:
        sources_list_lines.append(f"{src['name']}={src['version']}\n")
        for f in src["files"]:
            url = SNAPSHOT_URL.format(snapshot=snapshot, path=f["path"])
            tasks.append((url, f["sha256"], cache_dir / f["filename"]))

    with ThreadPoolExecutor(max_workers=4) as pool:
        fetched = [pool.submit(fetch_verified, url, sha, dest) for url, sha, dest in tasks]
        downloaded_paths = sorted(t.result() for t in fetched)

    sources_list_path = cache_dir / "sources.list"
    sources_list_path.write_text("".join(sorted(sources_list_lines)), encoding="utf-8")

    output_tar.parent.mkdir(parents=True, exist_ok=True)
    with tarfile.open(output_tar, "w", format=tarfile.PAX_FORMAT) as archive:
        archive.add(sources_list_path, arcname="sources.list")
        for path in downloaded_paths:
            archive.add(path, arcname=f"sources/{path.name}")
        for path in sorted(project.rglob("*")):
            if path.is_symlink() or not path.is_file():
                continue
            rel = path.relative_to(project)
            if should_include_packaging(rel):
                archive.add(path, arcname=f"packaging/{rel.as_posix()}")

    print(f"Wrote corresponding source ({version}) -> {output_tar} ({output_tar.stat().st_size / 1e6:.1f} MB)")


if __name__ == "__main__":
    main()
