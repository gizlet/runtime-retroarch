load("@gizlet_os//devops/bazel/krun:defs.bzl", "KRUN_ATTRS", "krun_action")

_ENV = {"LC_ALL": "C", "SOURCE_DATE_EPOCH": "1795325029", "TZ": "UTC"}

def _package_path(ctx, out):
    return out.path.removeprefix(ctx.bin_dir.path + "/" + ctx.label.package + "/")

def _quote(value):
    return "'" + value.replace("'", "'\\''") + "'"

def _guest_path(short_path):
    return "/in/" + ("external/" + short_path[3:] if short_path.startswith("../") else short_path)

def _retroarch_build_impl(ctx):
    out = ctx.outputs.out
    inputs = {
        ctx.file._script: "build_retroarch.sh",
        ctx.file._sysroot: "build_sysroot.sh",
    }
    for deb in ctx.files.build_debs:
        inputs[deb] = "debs/" + deb.basename
    for src in ctx.files.source_files:
        inputs[src] = "source/" + src.basename
    krun_action(
        ctx,
        root_disk = ctx.file.root,
        inputs = inputs,
        outputs = [out],
        command = ["/bin/sh", "/in/build_retroarch.sh", _package_path(ctx, out)],
        env = _ENV,
        cpus = 6,
        mem = 6144,
        mnemonic = "RetroArchBuild",
        progress_message = "Building %{output} from pinned Debian forky source",
    )
    return [DefaultInfo(files = depset([out]))]

retroarch_build = rule(
    implementation = _retroarch_build_impl,
    attrs = KRUN_ATTRS | {
        "build_debs": attr.label(mandatory = True, allow_files = [".deb"]),
        "source_files": attr.label(mandatory = True, allow_files = True),
        "out": attr.output(mandatory = True),
        "root": attr.label(mandatory = True, allow_single_file = True, cfg = "exec"),
        "_script": attr.label(default = ":build_retroarch.sh", allow_single_file = True),
        "_sysroot": attr.label(default = ":build_sysroot.sh", allow_single_file = True),
    },
)

def _retroarch_launcher_impl(ctx):
    out = ctx.outputs.out
    inputs = {
        ctx.file._script: "build_launcher.sh",
        ctx.file._sysroot: "build_sysroot.sh",
    }
    for deb in ctx.files.build_debs:
        inputs[deb] = "debs/" + deb.basename
    for src in ctx.files.srcs:
        inputs[src] = "src/" + src.basename
    krun_action(
        ctx,
        root_disk = ctx.file.root,
        inputs = inputs,
        outputs = [out],
        command = ["/bin/sh", "/in/build_launcher.sh", _package_path(ctx, out)],
        env = _ENV,
        cpus = 4,
        mem = 4096,
        mnemonic = "RetroArchLauncher",
        progress_message = "Compiling static ARM64 runner %{output}",
    )
    return [DefaultInfo(files = depset([out]), executable = out)]

retroarch_launcher = rule(
    implementation = _retroarch_launcher_impl,
    executable = True,
    attrs = KRUN_ATTRS | {
        "build_debs": attr.label(mandatory = True, allow_files = [".deb"]),
        "srcs": attr.label_list(mandatory = True, allow_files = [".c", ".h"]),
        "out": attr.output(mandatory = True),
        "root": attr.label(mandatory = True, allow_single_file = True, cfg = "exec"),
        "_script": attr.label(default = ":build_launcher.sh", allow_single_file = True),
        "_sysroot": attr.label(default = ":build_sysroot.sh", allow_single_file = True),
    },
)

def _retroarch_runtime_impl(ctx):
    out = ctx.outputs.out
    inputs = {
        ctx.file._script: "build_runtime.sh",
        ctx.file.retroarch: "retroarch.tar.gz",
        ctx.file.launcher: "launch",
        ctx.file.defaults_cfg: "config/defaults.cfg",
        ctx.file.gizlet_cfg: "config/gizlet.cfg",
        ctx.file.license_file: "LICENSE",
    }
    for deb in ctx.files.runtime_debs:
        inputs[deb] = "debs/" + deb.basename
    krun_action(
        ctx,
        root_disk = ctx.file.root,
        inputs = inputs,
        outputs = [out],
        command = ["/bin/sh", "/in/build_runtime.sh", _package_path(ctx, out)],
        env = _ENV,
        cpus = 4,
        mem = 4096,
        mnemonic = "RetroArchRuntime",
        progress_message = "Assembling RetroArch Schema 3 runtime %{output}",
    )
    return [DefaultInfo(files = depset([out]))]

retroarch_runtime = rule(
    implementation = _retroarch_runtime_impl,
    attrs = KRUN_ATTRS | {
        "runtime_debs": attr.label(mandatory = True, allow_files = [".deb"]),
        "retroarch": attr.label(mandatory = True, allow_single_file = True),
        "launcher": attr.label(mandatory = True, allow_single_file = True),
        "defaults_cfg": attr.label(mandatory = True, allow_single_file = True),
        "gizlet_cfg": attr.label(mandatory = True, allow_single_file = True),
        "license_file": attr.label(mandatory = True, allow_single_file = True),
        "out": attr.output(mandatory = True),
        "root": attr.label(mandatory = True, allow_single_file = True, cfg = "exec"),
        "_script": attr.label(default = ":build_runtime.sh", allow_single_file = True),
    },
)

def _retroarch_vm_test_impl(ctx):
    files = [ctx.file.src] + ctx.files.data
    paths = {f.short_path: _guest_path(f.short_path) for f in files}
    targets = [ctx.attr.src] + ctx.attr.data
    args = []
    for arg in ctx.attr.guest_args:
        expanded = ctx.expand_location(arg, targets)
        args.append(paths.get(expanded, expanded))

    env = {"TEST_TMPDIR": "/tmp", "LC_ALL": "C", "TZ": "UTC"}
    run_lines = [
        "set -u",
        "export PATH=/usr/sbin:/usr/bin:/sbin:/bin",
    ] + [
        "export %s=%s" % (k, _quote(v))
        for k, v in sorted(env.items())
    ] + [
        'if { [ "${KRUN_BACKEND:-}" = namespace ] || { /bin/mount -t tmpfs -o mode=1777,size=85% tmpfs /tmp && /bin/mount -t virtiofs out /out; }; } && cd /tmp; then',
        "    /bin/sh " + _quote(paths[ctx.file.src.short_path]) + "".join([" " + _quote(a) for a in args]),
        "    status=$?",
        "else",
        "    status=125",
        "fi",
        "echo $status > /in/.krun-status",
        "exit $status",
        "",
    ]
    run = ctx.actions.declare_file(ctx.label.name + ".krun-run")
    ctx.actions.write(run, "\n".join(run_lines))

    manifest = ctx.actions.declare_file(ctx.label.name + ".krun-inputs")
    entries = [(run, ".krun-run")] + [(f, paths[f.short_path][len("/in/"):]) for f in files]
    ctx.actions.write(manifest, "".join(["%s\t%s\n" % (f.short_path, dest) for f, dest in entries]))

    rootfs = ctx.file.root
    entry_args = ["/bin/sh", "-c", "{ [ -e /in/.krun-run ] || /bin/mount -t virtiofs in /in; } && exec /bin/sh /in/.krun-run"]
    launcher = ctx.actions.declare_file(ctx.label.name)
    ctx.actions.write(launcher, "\n".join([
        "#!/bin/sh",
        "exec " + " ".join([_quote(a) for a in [
            ctx.executable._krun_vm.short_path,
            "--krunfw",
            ctx.file._krunfw.short_path,
            "--root-disk",
            rootfs.short_path,
            "--cpus",
            str(ctx.attr.cpus),
            "--mem",
            str(ctx.attr.mem),
            "--inputs",
            manifest.short_path,
        ]]) + ' --outputs "$TEST_TMPDIR" -- ' + " ".join([_quote(a) for a in entry_args]),
        "",
    ]), is_executable = True)

    runfiles = ctx.runfiles(files = files + [run, manifest, rootfs, ctx.file._krunfw]).merge(
        ctx.attr._krun_vm[DefaultInfo].default_runfiles,
    )
    return [
        DefaultInfo(executable = launcher, runfiles = runfiles),
        testing.ExecutionInfo({"no-remote": "1", "no-sandbox": "1"}),
    ]

retroarch_vm_test = rule(
    implementation = _retroarch_vm_test_impl,
    attrs = KRUN_ATTRS | {
        "src": attr.label(mandatory = True, allow_single_file = [".sh"]),
        "data": attr.label_list(allow_files = True),
        "guest_args": attr.string_list(),
        "root": attr.label(mandatory = True, allow_single_file = True, cfg = "exec"),
        "cpus": attr.int(default = 4),
        "mem": attr.int(default = 4096),
    },
    test = True,
)
