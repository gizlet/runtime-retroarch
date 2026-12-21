# Gizlet RetroArch Runtime (`io.gizlet.runtime-retroarch`)

> **DEPRECATED & ARCHIVED**: This runtime has been retired and superseded by [`github.com/gizlet/runtime-rag`](https://github.com/gizlet/runtime-rag) (`v0.2.0`+), which now provides all 6 libretro cores (`nestopia`, `mgba`, `gambatte`, `bsnes_mercury_performance`, `beetle_pce_fast`, `beetle_wswan`) with native PPU layer separation. All live Gizlet Store ROM shells (NES, SNES, GB/GBC, GBA, PC Engine, WonderSwan) have been migrated to `github.com/gizlet/runtime-rag`. Existing published releases remain downloadable for backward compatibility with older installations, and no further updates will be published here.

Shared Schema 3 `kind = "runtime"` RetroArch runtime (`1.22.2`) for Gizlet OS (`Runtime 1`, Debian `forky` arm64 ABI), built reproducibly with Bazel and `@gizlet_os` (`libkrun` on Apple Silicon macOS, Linux namespaces on ARM64 Linux). The Debian `forky` snapshot in `runtime/*_packages.json` follows gizlet/os `runtime/packages.json`.

Requires Gizlet OS 0.11.9 or later: FreeType and PNG come from Runtime 1.

Invariants for contributors: [AGENTS.md](AGENTS.md). Cross-repo runtime contract: [gizlet/skill `runtimes.md`](https://github.com/gizlet/skill/blob/main/skills/gizlet-dev/references/runtimes.md).

## Using it from an app

An emulator app names this runtime as its `runner` and points `entry` at the ROM:

```toml
platform = "nes"

[[packages]]
target = "aarch64-unknown-linux-gnu"
tier = "lite"
runner = "github.com/gizlet/runtime-retroarch"
entry = "rom/game.nes"
args = ["--core", "nestopia"]
```

`--core` is optional: without it the core is inferred from the ROM extension (`.nes`/`.fds`/`.unf`/`.unif`, `.sfc`/`.smc`, `.gba`, `.gb`/`.gbc`, `.pce`, `.ws`/`.wsc`, case-insensitive).

## Runner Contract

```sh
bin/launch run --dir=<rom_dir> --entry=<rom_relpath> --save=<save_dir> [-- [--core <core>] [retroarch args...]]
bin/launch --version | --help
```

- `--entry` is a relative path inside `--dir`. If neither `--core` nor the extension selects a core, `launch` exits with code 2.
- `--dir` and `--save` fall back to `GIZLET_PAYLOAD_ROOT`/`GIZLET_APP_DIR` and `GIZLET_SAVE_DIR`.
- Inside the container the content is read-only at `/run/content` and `--save` is writable at `/save`. All RetroArch config, SRAM saves, states, screenshots, logs and `HOME`/XDG dirs live under `/save`.
- Controller mapping comes from `gizlet input resolve --sh`.
- `SIGTERM`/`SIGINT` are forwarded and the whole PID namespace is torn down on exit.
- `/run/pipewire` is bound read-only when present, and `PIPEWIRE_*`/`SPA_PLUGIN_DIR` point into Runtime 1.

The full environment, mount and sandbox contract is in [AGENTS.md](AGENTS.md).

## What `runtime.sqfs` Contains

- **RetroArch `1.22.2+dfsg-3`**: built from pinned Debian `forky` source with KMSDRM, EGL, GLES3, udev, ALSA, freetype, and zlib, without X11/Wayland/Qt/SDL/FFmpeg/Vulkan/PulseAudio/networking. Gizlet defaults are in `/usr/share/gizlet-retroarch/` (`config/defaults.cfg`, `config/gizlet.cfg`).
- **Free libretro cores** (pinned Debian `forky` packages + `libretro-core-info`):
  - `nestopia` (`nestopia_libretro.so`): NES
  - `mgba` (`mgba_libretro.so`): GBA / GB / GBC
  - `gambatte` (`gambatte_libretro.so`): GB / GBC
  - `bsnes_mercury_performance` (`bsnes_mercury_performance_libretro.so`): SNES
  - `beetle_pce_fast` (`mednafen_pce_fast_libretro.so`): PC Engine / TurboGrafx-16
  - `beetle_wswan` (`mednafen_wswan_libretro.so`): WonderSwan / WonderSwan Color
- **No duplicate system libraries**: glibc, Mesa/GLVND/GBM/DRM, ALSA, SDL, zlib, freetype, libpng16 and the rest of Runtime 1 are left out, and the build fails if any of them get in (list in [AGENTS.md](AGENTS.md)).

`bin/launch` sits next to `runtime.sqfs` in the `.gzl`. It is a static C binary (`src/`). It mounts `runtime.sqfs` (or `GIZLET_RUNNER_ROOT`) and binds Runtime 1 read-only at `/data/device/runtime/1`. Runtime 1 comes from `GIZLET_RUNTIME_1`, otherwise from the first of `/run/gizlet-ota-runtime`, `/data/device/runtime/1-current` or `/data/device/runtime/1` that has a loader. As non-root it runs in its own user and PID namespaces; as root, in a new PID namespace.

## Build, Test, and Package

```sh
./scripts/dev.sh test      # Shell syntax checks + bazel test //... (unit tests + QEMU Cortex-A35 120-frame smoke tests)
./scripts/dev.sh build     # Build //runtime:retroarch, //runtime:launcher, //runtime:runtime
./scripts/dev.sh package   # Build dist/*.gzl, dist/sources/*-NOTICE.md and *-source.tar
./scripts/dev.sh smoke     # ARM64 Linux host root + non-root .gzl runtime smoke test
./scripts/ci.sh            # test, then package, then smoke
```

Lockfiles under `runtime/` are refreshed with `python3 -I runtime/update_lock.py`.

## Licensing and Corresponding Source

- `bin/launch` and packaging scripts in this repository are licensed under the MIT License (`LICENSE`).
- RetroArch (`GPL-3.0-or-later`) and each libretro core/library keep their upstream licenses, preserved under `/usr/share/doc/<package>/copyright` inside `runtime.sqfs`.
- Full notices (`*-NOTICE.md`) and corresponding source archives (`*-source.tar`) are attached to each release.
