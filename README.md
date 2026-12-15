# Gizlet RetroArch Runtime (`io.gizlet.runtime-retroarch`)

Shared Schema 3 `kind = "runtime"` RetroArch runtime (`1.22.2`) for Gizlet OS (`Runtime 1`, Debian `forky` `20261208T000000Z` arm64 ABI), built reproducibly with Bazel and `@gizlet_os` (`libkrun` on Apple Silicon macOS, Linux namespaces on ARM64 Linux).

This revision uses FreeType and PNG from Runtime 1 in Gizlet OS v0.11.9 or later ([Gizlet OS #217](https://github.com/gizlet/os/pull/217)). On an older card, update the system before updating RetroArch.

## Included Components

- **RetroArch `1.22.2+dfsg-3`**: built from pinned Debian `forky` source with KMSDRM, EGL, GLES3, udev, ALSA, freetype, and zlib, without X11/Wayland/Qt/FFmpeg/Vulkan/PulseAudio/networking.
- **Free libretro cores** (from pinned Debian `forky` `20261208T000000Z` packages + `libretro-core-info`):
  - `nestopia` (`nestopia_libretro.so`) — NES
  - `mgba` (`mgba_libretro.so`) — GBA / GB / GBC
  - `gambatte` (`gambatte_libretro.so`) — GB / GBC
  - `bsnes_mercury_performance` (`bsnes_mercury_performance_libretro.so`) — SNES
  - `beetle_pce_fast` (`mednafen_pce_fast_libretro.so`) — PC Engine / TurboGrafx-16
  - `beetle_wswan` (`mednafen_wswan_libretro.so`) — WonderSwan / WonderSwan Color
- **Static `bin/launch` runner**: mounts `runtime.sqfs` (or `GIZLET_RUNNER_ROOT`), binds `GIZLET_RUNTIME_1` (`/data/device/runtime/1`) and its dynamic linker (`/lib/ld-linux-aarch64.so.1`), mounts `--dir` read-only, isolates all configs/SRAM saves/states/screenshots/logs inside `--save`, applies `gizlet input resolve --sh`, and forwards `SIGTERM`/`SIGINT` with namespace cleanup.
- Zero duplicate system libraries: `libc6`, Mesa/GLVND/GBM/DRM, ALSA, SDL2, and Runtime 1 libraries are excluded from `runtime.sqfs`.

## Runner Contract

```sh
bin/launch run --dir=<rom_dir> --entry=<rom_relpath> --save=<save_dir> -- --core <core> [extra args]
```

## Runtime 1 graphics

After entering its private mount namespace, the launcher checks the
read-only Runtime 1 at `/data/device/runtime/1`. Mesa images retain their
DRI and GBM plugin paths. A G31 image must supply a complete, unmixed
driver set and a matching `gizlet-gl-info --g31-verify-payload` verifier.
The launcher checks the payload before starting the application. A failed
check stops the launch without switching drivers.

The G31 child uses Runtime 1's library directory first, selects the exact
EGL vendor and Vulkan ICD manifests from the same mount, and has a private
temporary cache. These settings do not enable Vulkan rendering in this
GLES build or establish hardware support.

Run `bazel test //src:runtime_graphics_test` to exercise layout detection
and the verifier handshake without a GPU.

## Build, Test, and Package

```sh
./scripts/dev.sh test      # Shell syntax checks + bazel test //... (unit tests + QEMU Cortex-A35 120-frame smoke tests)
./scripts/dev.sh build     # Build //runtime:retroarch, //runtime:launcher, //runtime:runtime
./scripts/dev.sh package   # Build dist/*.gzl, *-NOTICE.md, and *-source.tar
./scripts/dev.sh smoke     # ARM64 Linux host root + non-root .gzl runtime smoke test
```

Lockfiles under `runtime/` are refreshed with `python3 -I runtime/update_lock.py`.

## Licensing and Corresponding Source

- `bin/launch` and packaging scripts in this repository are licensed under the MIT License (`LICENSE`).
- RetroArch (`GPL-3.0-or-later`) and each libretro core/library keep their upstream licenses, preserved under `/usr/share/doc/<package>/copyright` inside `runtime.sqfs`.
- Full notices (`*-NOTICE.md`) and corresponding source archives (`*-source.tar`) are attached to each release.
