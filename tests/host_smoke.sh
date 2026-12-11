#!/bin/sh
# Host-level ARM64 Linux verification for the packaged .gzl:
#   1. Unpacks .gzl, verifies CHECKSUMS, Schema 3 manifest.json, static bin/launch
#   2. Verifies root self-mounted runtime.sqfs (`bin/launch run` without GIZLET_RUNNER_ROOT)
#   3. Verifies unprivileged user-namespace execution (`GIZLET_RUNNER_ROOT` as non-root user)
#   4. Verifies refusal when non-root and GIZLET_RUNNER_ROOT is unset
set -eu

dist=${1:-dist}
project=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
gzl=$(ls -t "$dist"/io.gizlet.runtime-retroarch-*-aarch64-unknown-linux-gnu-lite.gzl | head -n 1)

work=$(mktemp -d)
mnt=$work/mnt
cleanup() {
    sudo umount "$mnt" 2>/dev/null || true
    sudo rm -rf "$work"
}
trap cleanup EXIT

fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }

pkg=$work/pkg
mkdir -p "$pkg" "$mnt"
python3 -I -m zipfile -e "$gzl" "$pkg"
chmod 0755 "$pkg/bin/launch"
(cd "$pkg" && sha256sum --quiet -c CHECKSUMS)

python3 - "$pkg/manifest.json" "$project/gizlet.toml" <<'PY'
import json, sys
m = json.loads(open(sys.argv[1]).read())
assert m["schema"] == 3, m
assert m["kind"] == "runtime", m
assert m["id"] == "io.gizlet.runtime-retroarch", m
assert m["runtime"] == 1, m
assert m["target"] == "aarch64-unknown-linux-gnu", m
assert m["tier"] == "lite", m
assert m["entry"] == "bin/launch", m
assert m["rootfs"] == "runtime.sqfs", m
PY

# Verify NOTICE.md and -source.tar exist in dist/sources/.
version=$(python3 -c 'import json, sys; print(json.load(open(sys.argv[1]))["version"])' "$pkg/manifest.json")
[ -s "$dist/sources/io.gizlet.runtime-retroarch-$version-NOTICE.md" ] || fail "missing NOTICE.md"
[ -s "$dist/sources/io.gizlet.runtime-retroarch-$version-source.tar" ] || fail "missing -source.tar"

# Build Runtime 1 fixture from Bazel's fetched @forky_test debs.
output_base=$(bazel info output_base)
rt1_unpack=$work/rt1_unpack
rt1=$work/rt1
mkdir -p "$rt1_unpack" "$rt1/lib" "$rt1/share"
for deb in $(find "$output_base/external" -path '*forky_test*/debs/*.deb' | sort); do
    case "${deb##*/}" in
        qemu-user.deb|qemu-user_*.deb) ;;
        *) dpkg-deb -x "$deb" "$rt1_unpack" ;;
    esac
done
for d in "$rt1_unpack/usr/lib/aarch64-linux-gnu" "$rt1_unpack/lib/aarch64-linux-gnu"; do
    [ -d "$d" ] && cp -a "$d/." "$rt1/lib/"
done
if [ ! -e "$rt1/lib/ld-linux-aarch64.so.1" ]; then
    for cand in "$rt1_unpack/lib/ld-linux-aarch64.so.1" "$rt1_unpack/usr/lib/ld-linux-aarch64.so.1" "$rt1/lib/ld-linux-aarch64.so.1"; do
        [ -e "$cand" ] && cp -a "$cand" "$rt1/lib/ld-linux-aarch64.so.1" && break
    done
fi
[ -d "$rt1_unpack/usr/share/alsa" ] && cp -a "$rt1_unpack/usr/share/alsa" "$rt1/share/alsa"

content=$work/content
mkdir -p "$content"
python3 -I "$project/tests/make_roms.py" "$content"
chmod -R a-w "$content"

# 1. Non-root without GIZLET_RUNNER_ROOT must fail cleanly.
if [ "$(id -u)" -ne 0 ]; then
    mkdir -p "$work/save-refused"
    if GIZLET_RUNTIME_1="$rt1" "$pkg/bin/launch" run --dir="$content" --entry="test.nes" \
        --save="$work/save-refused" -- --core nestopia 2>"$work/refused.err"; then
        fail "launch ran as non-root without GIZLET_RUNNER_ROOT"
    fi
    grep -q 'GIZLET_RUNNER_ROOT' "$work/refused.err"
fi

# 2. Root self-mounted runtime.sqfs (`bin/launch` loop-mounts runtime.sqfs itself).
save_root=$work/save-root
mkdir -p "$save_root"
cat > "$save_root/headless.cfg" <<'EOF'
video_driver = "null"
audio_driver = "null"
input_driver = "null"
input_joypad_driver = "null"
EOF
sudo GIZLET_RUNTIME_1="$rt1" "$pkg/bin/launch" run \
    --dir="$content" --entry="test.nes" --save="$save_root" \
    -- --core nestopia --max-frames=120 --verbose --appendconfig /save/headless.cfg
grep -q 'Content ran for' "$save_root/logs/retroarch.log" || fail "root self-mount did not run 120 frames"

# 3. Non-root with GIZLET_RUNNER_ROOT mounted read-only, nodev, nosuid.
if [ "$(id -u)" -ne 0 ]; then
    sudo mount -t squashfs -o loop,ro,nodev,nosuid "$pkg/runtime.sqfs" "$mnt"
    save_user=$work/save-user
    mkdir -p "$save_user"
    cat > "$save_user/headless.cfg" <<'EOF'
video_driver = "null"
audio_driver = "null"
input_driver = "null"
input_joypad_driver = "null"
EOF
    GIZLET_RUNTIME_1="$rt1" GIZLET_RUNNER_ROOT="$mnt" "$pkg/bin/launch" run \
        --dir="$content" --entry="test.gba" --save="$save_user" \
        -- --core mgba --max-frames=120 --verbose --appendconfig /save/headless.cfg
    grep -q 'Content ran for' "$save_user/logs/retroarch.log" || fail "no-root GIZLET_RUNNER_ROOT did not run 120 frames"
    [ "$(stat -c %u "$save_user/logs/retroarch.log")" = "$(id -u)" ] || fail "save file not owned by caller user"
fi

echo "host_smoke.sh: all host GZL checks passed"
