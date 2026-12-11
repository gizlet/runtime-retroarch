#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
project=$PWD
dist=${GIZLET_DIST:-"$project/dist"}
python=${PYTHON:-python3}
bazel=${BAZEL:-bazel}
target=aarch64-unknown-linux-gnu

extract_docs_from_sqfs() {
    sqfs=$1
    out_docs=$2
    if command -v unsquashfs >/dev/null 2>&1; then
        unsquashfs -q -no-xattrs -d "$out_docs" "$sqfs" usr/share/doc
        return
    fi
    mkdir -p "$out_docs/usr/share/doc"
}

case ${1:-} in
    build)
        "$bazel" build //runtime:retroarch //runtime:launcher //runtime:runtime
        ;;
    test)
        for script in scripts/dev.sh scripts/ci.sh runtime/build_sysroot.sh \
            runtime/build_retroarch.sh runtime/build_launcher.sh runtime/build_runtime.sh \
            tests/smoke.sh; do
            sh -n "$script"
        done
        "$bazel" test //...
        ;;
    package)
        if [ "$#" -gt 2 ] || [ "${2:-$target}" != "$target" ]; then
            echo "This project packages $target." >&2
            exit 2
        fi
        "$bazel" build //runtime:launcher //runtime:runtime
        mkdir -p "$dist" "$dist/sources"
        staging=$(mktemp -d)
        docs_tmp=$(mktemp -d)
        trap 'rm -rf "$staging" "$docs_tmp"' EXIT
        mkdir -p "$staging/bin" "$staging/licenses"
        install -m 755 bazel-bin/runtime/launch "$staging/bin/launch"
        install -m 644 bazel-bin/runtime/runtime.sqfs "$staging/runtime.sqfs"
        install -m 644 LICENSE "$staging/licenses/io.gizlet.runtime-retroarch-MIT.txt"
        "$python" scripts/manifest.py gizlet.toml "$staging/manifest.json"
        version=$("$python" -c 'import json, sys; print(json.load(open(sys.argv[1]))["version"])' "$staging/manifest.json")

        extract_docs_from_sqfs "$staging/runtime.sqfs" "$docs_tmp"
        "$python" scripts/notice.py runtime/sources.lock.json "$docs_tmp/usr/share/doc" "$version" "$staging/NOTICE.md"
        cp "$staging/NOTICE.md" "$dist/sources/io.gizlet.runtime-retroarch-$version-NOTICE.md"

        "$python" scripts/pack.py "$staging" "$dist"
        "$python" scripts/sources.py runtime/sources.lock.json "$version" \
            "$dist/sources/io.gizlet.runtime-retroarch-$version-source.tar"
        ls -lh "$dist" "$dist/sources"
        ;;
    smoke)
        if [ "$(uname -s)/$(uname -m)" != Linux/aarch64 ]; then
            echo "Run host smoke test on ARM64 Linux." >&2
            exit 2
        fi
        exec sh "$project/tests/host_smoke.sh" "$dist"
        ;;
    *)
        echo "Usage: $0 build|test|package [TARGET]|smoke" >&2
        exit 2
        ;;
esac
