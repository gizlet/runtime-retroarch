load("@gizlet_os//devops/bazel/debian:repositories.bzl", "debian_packages")

_SNAPSHOT_URL = "https://snapshot.debian.org/archive/debian/{snapshot}/{path}"

def _retroarch_source_impl(ctx):
    lock = json.decode(ctx.read(ctx.attr.lock))
    base_snapshot = lock["snapshot"]
    downloads = []
    files = []
    for src in lock["sources"]:
        if src["name"] != "retroarch":
            continue
        for f in src["files"]:
            downloads.append(ctx.download(
                url = _SNAPSHOT_URL.format(snapshot = base_snapshot, path = f["path"]),
                output = f["filename"],
                sha256 = f["sha256"],
                block = False,
            ))
            files.append(f["filename"])
    if not files:
        fail("retroarch source entry not found in sources.lock.json")
    for d in downloads:
        d.wait()
    ctx.file("BUILD.bazel", """\
package(default_visibility = ["//visibility:public"])

filegroup(
    name = "files",
    srcs = {files},
)
""".format(files = repr(files)))

retroarch_source = repository_rule(
    implementation = _retroarch_source_impl,
    attrs = {
        "lock": attr.label(mandatory = True, allow_single_file = True),
    },
)

def _debian_impl(module_ctx):
    debian_packages(name = "bookworm", bootstrap = True, lock = Label("//runtime:bookworm_packages.lock.json"))
    debian_packages(name = "forky_build", lock = Label("//runtime:build_packages.lock.json"))
    debian_packages(name = "forky_runtime", lock = Label("//runtime:runtime_packages.lock.json"))
    debian_packages(name = "forky_test", lock = Label("//runtime:test_packages.lock.json"))
    retroarch_source(name = "retroarch_source", lock = Label("//runtime:sources.lock.json"))
    return module_ctx.extension_metadata(reproducible = True)

debian = module_extension(implementation = _debian_impl)
