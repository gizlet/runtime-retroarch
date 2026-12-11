#!/usr/bin/env python3
"""Generates Schema 3 manifest.json from gizlet.toml."""

import ast
import json
from pathlib import Path, PurePosixPath
import re
import shutil
import sys


def load_toml(text: str) -> dict:
    try:
        import tomllib
        return tomllib.loads(text)
    except ModuleNotFoundError:
        pass

    # Minimal TOML fallback for Python < 3.11 (supports tables, array-of-tables,
    # strings, ints, booleans, and comments as used in gizlet.toml).
    root: dict = {}
    current = root
    for raw in text.splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        # Strip trailing comment outside quotes.
        in_str = False
        esc = False
        cleaned = []
        for ch in raw:
            if in_str:
                cleaned.append(ch)
                if esc:
                    esc = False
                elif ch == "\\":
                    esc = True
                elif ch == '"':
                    in_str = False
            else:
                if ch == '"':
                    in_str = True
                    cleaned.append(ch)
                elif ch == "#":
                    break
                else:
                    cleaned.append(ch)
        line = "".join(cleaned).strip()
        if not line:
            continue
        if line.startswith("[[") and line.endswith("]]"):
            key = line[2:-2].strip()
            arr = root.setdefault(key, [])
            item: dict = {}
            arr.append(item)
            current = item
            continue
        if line.startswith("[") and line.endswith("]"):
            key = line[1:-1].strip()
            tbl = root.setdefault(key, {})
            current = tbl
            continue
        m = re.match(r'^([A-Za-z0-9_-]+)\s*=\s*(.+)$', line)
        if not m:
            raise ValueError(f"Unsupported TOML line: {line}")
        k, v = m.group(1), m.group(2).strip()
        if v == "true":
            val = True
        elif v == "false":
            val = False
        elif re.fullmatch(r'-?\d+', v):
            val = int(v)
        elif v.startswith('"') and v.endswith('"'):
            val = ast.literal_eval(v)
        else:
            val = json.loads(v)
        current[k] = val
    return root


def main() -> None:
    if len(sys.argv) != 3:
        sys.exit(f"usage: {sys.argv[0]} GIZLET_TOML OUTPUT_MANIFEST")

    source, output = (Path(arg) for arg in sys.argv[1:])
    gizlet = load_toml(source.read_text(encoding="utf-8"))
    packages = gizlet.get("packages", [])
    if len(packages) != 1:
        sys.exit(f"{source}: expected one [[packages]] entry, found {len(packages)}")

    kind = gizlet.get("kind", "app")
    if kind != "runtime":
        sys.exit(f"{source}: expected kind = 'runtime', found {kind!r}")

    pkg = packages[0]
    manifest = {
        "schema": 3,
        "kind": kind,
    }
    for key in ("id", "name", "names", "version", "description", "descriptions", "color"):
        if key in gizlet:
            manifest[key] = gizlet[key]

    manifest["runtime"] = gizlet.get("runtime", 1)
    for key in ("target", "tier", "entry"):
        if key not in pkg:
            sys.exit(f"{source}: [[packages]] missing {key}")
        manifest[key] = pkg[key]

    if "rootfs" not in pkg:
        sys.exit(f"{source}: [[packages]] missing rootfs")
    rootfs = PurePosixPath(pkg["rootfs"])
    if rootfs.is_absolute() or ".." in rootfs.parts or str(rootfs) == ".":
        sys.exit(f"{source}: rootfs must be a relative file inside the package")
    manifest["rootfs"] = str(rootfs)

    if "mount_names" in pkg:
        manifest["mount_names"] = list(pkg["mount_names"])

    if "icon" in gizlet:
        icon = source.parent / gizlet["icon"]
        manifest["icon"] = f"icon{icon.suffix}"
        shutil.copyfile(icon, output.parent / manifest["icon"])

    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(json.dumps(manifest, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
