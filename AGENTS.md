# runtime-retroarch

`io.gizlet.runtime-retroarch`: RetroArch 1.22.2 plus free libretro cores (nestopia, mgba, gambatte, bsnes_mercury_performance, beetle_pce_fast, beetle_wswan) as a Schema 3 `kind = "runtime"` package (`runtime = 1`, `rootfs = "runtime.sqfs"`, `entry = "bin/launch"`; no `mount_names` or `runtimes`). See `README.md` for details.

## Runner contract

`bin/launch run --dir=<dir> --entry=<relpath> --save=<save_dir> [-- [--core <core>] [retroarch args...]]`, plus `launch --version | --help` (`src/cli.c`).
- `--entry` must be a relative POSIX path with no empty, `.` or `..` segments. The core comes from `--core` (before or after `--`; aliases in `CORE_TABLE`), otherwise from the entry's extension (`EXT_TABLE`). If neither gives a core, `launch` exits with code 2.
- Reads `GIZLET_APP_ID`, `GIZLET_PAYLOAD_ROOT`/`GIZLET_APP_DIR` (fallback for `--dir`), `GIZLET_SAVE_DIR` (fallback for `--save`), `GIZLET_RUNTIME_1`, `GIZLET_RUNNER_ROOT` (or `GIZLET_ROOTFS`) and `GIZLET_LANG`. It also reads `GIZLET_CLI`, the CLI used to run `gizlet input resolve --sh`. If `GIZLET_CLI` is unset it tries `/usr/bin/gizlet`, then `PATH`, then the built-in default from `src/input_cfg.c`.
- A non-root launch requires `GIZLET_RUNNER_ROOT`. A root launch without it mounts the `runtime.sqfs` found next to `bin/launch` or one directory above it.
- In the container, content is read-only at `/run/content` and `--save` is writable at `/save`. All RetroArch state lives under `/save`: config, saves, states, screenshots, logs and `HOME`/XDG dirs. RetroArch always gets `--appendconfig /usr/share/gizlet-retroarch/gizlet.cfg|/run/retroarch/launch.cfg`. Host files passed with `--config`/`--appendconfig` are copied into `/run/retroarch`.

## Invariants

- **Runtime 1**: taken from `$GIZLET_RUNTIME_1`; otherwise `launch` tries `/run/gizlet-ota-runtime`, `/data/device/runtime/1-current` and `/data/device/runtime/1`, in that order. A candidate must contain `lib/ld-linux-aarch64.so.1`. Runtime 1 is bind-mounted read-only at `/data/device/runtime/1`, and its loader is bind-mounted onto `/lib/ld-linux-aarch64.so.1` over a tmpfs `/lib`. `build_runtime.sh` makes `/lib` in the rootfs a real empty directory, never a symlink. `LD_LIBRARY_PATH`, `__EGL_VENDOR_LIBRARY_DIRS`, `LIBGL_DRIVERS_PATH`, `GBM_BACKENDS_PATH` and `ALSA_CONFIG_*` point into Runtime 1.
- **No duplicate system libraries**: `runtime/build_runtime.sh` fails if `runtime.sqfs` contains any of these:
  - glibc and the loader, `libstdc++`, `libgcc_s`
  - Mesa/GLVND/GBM/DRM/LLVM, including `dri/`
  - ALSA (`libasound*`, `alsa-lib/`, `share/alsa`), SDL, libudev
  - zlib, zstd, FLAC, freetype, libpng16, gconv
  - any absolute symlink

  Runtime 1 supplies these (see gizlet/os `runtime/README.md`). Add to the list; never weaken it.
- **Execution model**: `bin/launch` is a static C binary (`src/`, built with `-static`). As non-root it runs `unshare(CLONE_NEWUSER|CLONE_NEWPID)` and maps only its own UID and GID (`setgroups` deny). As root it unshares only `CLONE_NEWPID`. A PID 1 supervisor then:
  - unshares the mount namespace
  - builds a staging root: the runner root or squashfs read-only; tmpfs at `/tmp`, `/run`, `/lib` and `/dev`; `/proc`; `/sys` read-only; the `null`/`zero`/`random`/`urandom`/`full`/`tty` device nodes; `/dev/shm`
  - runs `pivot_root`
  - execs `/usr/bin/retroarch` with `no_new_privs`, and with every capability dropped when in a user namespace
- **Optional host binds**: `/dev/dri`, `/dev/input`, `/dev/snd`, `/run/udev`, `/run/pipewire` and `/etc/asound.conf` are bound read-only when they exist on the host and skipped when they don't (`/run/pipewire` also gets `nosuid,nodev,noexec`). The RetroArch environment always sets `PIPEWIRE_RUNTIME_DIR=/run/pipewire`, `PIPEWIRE_CONFIG_DIR=/data/device/runtime/1/share/pipewire`, `PIPEWIRE_MODULE_DIR=/data/device/runtime/1/lib/pipewire-0.3` and `SPA_PLUGIN_DIR=/data/device/runtime/1/lib/spa-0.2`. `tests/smoke.sh` checks the `/run/pipewire` bind and these variables.
- **Unprivileged and clean exit**: must run as an unprivileged UID without host `CAP_SYS_ADMIN` or `/dev/uinput`. The smoke tests run it as UID 20001 with `NoNewPrivs=1` and an unwritable `HOME`/`TMPDIR`. SIGTERM/SIGINT are forwarded. PID 1 sends SIGTERM to the whole namespace, then SIGKILL after 3 s, and exits with 128+signal. No orphan processes may remain; the smoke test checks this.
- **Build**: Bazel only: `MODULE.bazel` depends on `gizlet_os`, which provides `debian_rootfs` and `krun_action`. The build is the same on macOS (libkrun) and on `ubuntu-24.04-arm` CI; never run bare `mmdebstrap`. The Debian `forky` snapshot in `runtime/{build,runtime,test}_packages.json` must match gizlet/os `runtime/packages.json`. Refresh the locks with `python3 -I runtime/update_lock.py`. Validate with `./scripts/ci.sh`, which runs `./scripts/dev.sh test`, then `package`, then `smoke`; `smoke` needs ARM64 Linux.
- **Compliance**: `./scripts/dev.sh package` puts `NOTICE.md` into the `.gzl` and writes `dist/sources/io.gizlet.runtime-retroarch-<version>-NOTICE.md` and `-source.tar` (`scripts/notice.py`, `scripts/sources.py`, using `runtime/sources.lock.json`). Every package's `/usr/share/doc/*/copyright` stays in the rootfs.
