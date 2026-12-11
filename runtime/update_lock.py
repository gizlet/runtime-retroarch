#!/usr/bin/env python3
"""Resolve Debian forky arm64 snapshot locks and corresponding source lock.

Usage:
  python3 -I runtime/update_lock.py
"""

import json
import lzma
from pathlib import Path
import re
import urllib.request

SNAPSHOT_URL = "https://snapshot.debian.org/archive/debian/{snapshot}/"
RUNTIME_DIR = Path(__file__).resolve().parent


def fetch(url: str) -> bytes:
    with urllib.request.urlopen(url, timeout=300) as response:
        return response.read()


def parse_paragraphs(text: str):
    for block in text.split("\n\n"):
        fields, key = {}, None
        for line in block.splitlines():
            if line[:1] in (" ", "\t") and key:
                fields[key] += "\n" + line
            elif ":" in line:
                key, value = line.split(":", 1)
                fields[key] = value.strip()
        if "Package" in fields:
            yield fields


def relations(value: str):
    groups = []
    for group in value.split(","):
        names = [re.sub(r"[\s(\[<].*", "", alt.strip()).split(":")[0] for alt in group.split("|")]
        names = [name for name in names if name]
        if names:
            groups.append(names)
    return groups


def load_binary_index(snapshot: str, suite: str, arch: str):
    base = SNAPSHOT_URL.format(snapshot=snapshot)
    url = f"{base}dists/{suite}/main/binary-{arch}/Packages.xz"
    packages = {}
    providers = {}
    for fields in parse_paragraphs(lzma.decompress(fetch(url)).decode("utf-8")):
        name = fields["Package"]
        packages.setdefault(name, fields)
        for virtual in relations(fields.get("Provides", "")):
            providers.setdefault(virtual[0], []).append(name)
    return packages, providers


def resolve_spec(spec_path: Path, packages, providers):
    spec = json.loads(spec_path.read_text(encoding="utf-8"))
    prefer = spec.get("prefer", {})
    exclude = set(spec.get("exclude", []))

    def choose(alternatives, selected):
        for name in alternatives:
            if name in selected:
                return name
        for name in alternatives:
            if name in prefer:
                return prefer[name]
            if name in packages and name not in exclude:
                return name
            candidates = [p for p in providers.get(name, []) if p not in exclude]
            if candidates:
                return next((p for p in candidates if p in selected), sorted(candidates)[0])
        raise SystemExit(f"Unresolvable dependency in {spec_path.name}: {' | '.join(alternatives)}")

    roots = []
    if spec.get("required", True):
        roots = [n for n, f in packages.items() if f.get("Priority") == "required" and n not in exclude]
    roots += spec["packages"]
    selected, queue = set(), list(roots)
    while queue:
        name = choose([queue.pop()], selected)
        if name in selected:
            continue
        selected.add(name)
        fields = packages[name]
        for key in ("Pre-Depends", "Depends"):
            for alternatives in relations(fields.get(key, "")):
                if any(alt in exclude for alt in alternatives):
                    continue
                queue.append(choose(alternatives, selected))

    standalone = set(spec.get("standalone", []))
    for name in sorted(standalone):
        if name in selected:
            raise SystemExit(f"{name} is both standalone and a dependency")
        if name not in packages:
            raise SystemExit(f"Unknown standalone package: {name}")

    lock = {
        "snapshot": spec["snapshot"],
        "suite": spec["suite"],
        "architecture": spec["architecture"],
        "packages": [
            {
                "name": name,
                "version": packages[name]["Version"],
                "path": packages[name]["Filename"],
                "sha256": packages[name]["SHA256"],
                "size": int(packages[name]["Size"]),
            } | ({"standalone": True} if name in standalone else {})
            for name in sorted(selected | standalone)
        ],
    }
    out = spec_path.with_name(spec_path.stem + ".lock.json")
    out.write_text(json.dumps(lock, indent=1, sort_keys=True) + "\n", encoding="utf-8")
    total = sum(p["size"] for p in lock["packages"])
    print(f"{len(lock['packages'])} packages, {total / 1e6:.1f} MB -> {out}")
    return lock


def resolve_sources(snapshot: str, suite: str, packages, build_lock, runtime_lock):
    base = SNAPSHOT_URL.format(snapshot=snapshot)
    src_url = f"{base}dists/{suite}/main/source/Sources.xz"
    needed_bins = {p["name"]: p["version"] for p in runtime_lock["packages"]}
    needed_bins["libc6-dev"] = next(
        p["version"] for p in build_lock["packages"] if p["name"] == "libc6-dev"
    )
    source_versions = set()
    for bin_name, bin_ver in needed_bins.items():
        fields = packages[bin_name]
        if fields["Version"] != bin_ver:
            raise SystemExit(f"Version mismatch for {bin_name}: {fields['Version']} != {bin_ver}")
        src_name, _, override = fields.get("Source", bin_name).partition(" ")
        source_versions.add((src_name, override.strip("()") or bin_ver))

    # Also include retroarch from the same pinned snapshot.
    retroarch_ver = packages["retroarch"]["Version"]
    ra_src, _, ra_override = packages["retroarch"].get("Source", "retroarch").partition(" ")
    source_versions.add((ra_src, ra_override.strip("()") or retroarch_ver))

    sources_out = []
    remaining = set(source_versions)
    for fields in parse_paragraphs(lzma.decompress(fetch(src_url)).decode("utf-8")):
        key = (fields["Package"], fields["Version"])
        if key not in remaining:
            continue
        remaining.remove(key)
        files = []
        for line in fields["Checksums-Sha256"].splitlines():
            if not line.strip():
                continue
            checksum, size_str, filename = line.split()
            files.append({
                "filename": filename,
                "path": f"{fields['Directory']}/{filename}",
                "sha256": checksum,
                "size": int(size_str),
            })
        sources_out.append({
            "name": fields["Package"],
            "version": fields["Version"],
            "files": sorted(files, key=lambda x: x["filename"]),
        })
    if remaining:
        raise SystemExit(f"Missing sources in pinned index: {sorted(remaining)}")

    sources_out.sort(key=lambda x: x["name"])
    lock = {
        "snapshot": snapshot,
        "suite": suite,
        "sources": sources_out,
    }
    out = RUNTIME_DIR / "sources.lock.json"
    out.write_text(json.dumps(lock, indent=1, sort_keys=True) + "\n", encoding="utf-8")
    total = sum(f["size"] for s in sources_out for f in s["files"])
    print(f"{len(sources_out)} source packages, {total / 1e6:.1f} MB -> {out}")


def main():
    bookworm_spec = json.loads((RUNTIME_DIR / "bookworm_packages.json").read_text(encoding="utf-8"))
    bw_pkgs, bw_prov = load_binary_index(
        bookworm_spec["snapshot"], bookworm_spec["suite"], bookworm_spec["architecture"]
    )
    resolve_spec(RUNTIME_DIR / "bookworm_packages.json", bw_pkgs, bw_prov)

    build_spec = json.loads((RUNTIME_DIR / "build_packages.json").read_text(encoding="utf-8"))
    snapshot = build_spec["snapshot"]
    suite = build_spec["suite"]
    arch = build_spec["architecture"]
    packages, providers = load_binary_index(snapshot, suite, arch)
    build_lock = resolve_spec(RUNTIME_DIR / "build_packages.json", packages, providers)
    runtime_lock = resolve_spec(RUNTIME_DIR / "runtime_packages.json", packages, providers)
    resolve_spec(RUNTIME_DIR / "test_packages.json", packages, providers)
    resolve_sources(snapshot, suite, packages, build_lock, runtime_lock)


if __name__ == "__main__":
    main()
