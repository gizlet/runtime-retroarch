/* Host regression test for the container-visible layout. The test executable
 * also stands in for the OS verifier to exercise the exact exec handshake. */
#define _GNU_SOURCE
#define _DARWIN_C_SOURCE
#define CONTAINER_RUNTIME_1 "rt"
#define RUNNER_LIB "runner-lib"
#define G31_VERIFY_TIMEOUT_MS 1000
#include "runtime_graphics.h"

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "runtime_graphics_test:%d: %s\n", __LINE__, #expr); exit(1); \
} } while (0)

static void write_fixture(const char *name) {
    FILE *f = fopen(name, "wb");
    CHECK(f && fputs("fixture", f) >= 0 && fclose(f) == 0);
}

static void copy_verifier(FILE *source) {
    FILE *out = fopen(G31_PROBE, "wb");
    CHECK(out);
    char buf[8192];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), source))) CHECK(fwrite(buf, 1, n, out) == n);
    CHECK(!ferror(source) && fclose(source) == 0 && fclose(out) == 0);
    CHECK(chmod(G31_PROBE, 0700) == 0);
}

int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "--g31-verify-payload")) {
        const char *mode = getenv("TEST_PROBE");
        if (!mode) return 2;
        if (!strcmp(mode, "ignore")) return 0;
        CHECK(!strcmp(getenv("VK_DRIVER_FILES"), ICD_DIR "/g31_icd.json"));
        CHECK(!strcmp(getenv("__EGL_VENDOR_LIBRARY_FILENAMES"), EGL_DIR "/50_g31.json"));
        alarm(6);
        if (!strcmp(mode, "silent")) pause();
        if (!strcmp(mode, "partial")) {
            CHECK(write(STDOUT_FILENO, "G31", 3) == 3);
            pause();
        }
        puts("G31 payload: ok");
        CHECK(fflush(stdout) == 0);
        if (!strcmp(mode, "closed")) {
            close(STDOUT_FILENO);
            pause();
        }
        if (!strcmp(mode, "inherited")) {
            pid_t child = fork();
            CHECK(child >= 0);
            if (!child) {
                alarm(6);
                pause();
            }
        }
        if (!strcmp(mode, "extra")) puts("unexpected output");
        return strcmp(mode, "fail") == 0;
    }
    FILE *self = fopen(argv[0], "rb");
    CHECK(self);
    const char *base = getenv("TEST_TMPDIR");
    if (!base) base = getenv("TMPDIR");
    char work[PATH_MAX];
    CHECK(base && snprintf(work, sizeof(work), "%s/graphics.XXXXXX", base) < (int)sizeof(work));
    CHECK(mkdtemp(work) && chdir(work) == 0);
    const char *dirs[] = {
        "rt", "rt/bin", "rt/lib", "rt/share", "rt/share/doc", "rt/share/glvnd",
        "rt/share/vulkan", EGL_DIR, ICD_DIR, RUNNER_LIB,
    };
    for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); ++i) CHECK(!mkdir(dirs[i], 0700));
    write_fixture(EGL_DIR "/50_mesa.json");
    CHECK(graphics_mode() == 0);
    CHECK(!symlink("missing", "rt/lib/libg31_core.so.1"));
    CHECK(graphics_mode() < 0);
    CHECK(!unlink("rt/lib/libg31_core.so.1"));
    CHECK(!mkdir("rt/share/doc/g31", 0700));
    CHECK(graphics_mode() < 0);
    const char *files[] = {
        "rt/share/doc/g31/graphics.json", "rt/lib/libg31_core.so.1", "rt/lib/libEGL_g31.so.0",
        "rt/lib/libvulkan_g31.so", "rt/lib/libgbm.so.1", EGL_DIR "/50_g31.json",
        ICD_DIR "/g31_icd.json", "rt/lib/libEGL.so.1", "rt/lib/libGLESv2.so.2",
        "rt/lib/libGLdispatch.so.0", "rt/lib/libdrm.so.2", "rt/lib/libvulkan.so.1",
    };
    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); ++i) write_fixture(files[i]);
    copy_verifier(self);
    CHECK(graphics_mode() < 0);
    CHECK(!unlink(EGL_DIR "/50_mesa.json"));
    CHECK(graphics_mode() == 1);
    const char *bad[] = {
        "rt/lib/libEGL_mesa.so.0", "rt/lib/libGLX_g31.so.0", "rt/lib/libgallium-26.so",
        "rt/lib/libvulkan_lvp.so", "rt/lib/dri", "rt/lib/gbm", ICD_DIR "/panfrost_icd.json",
        RUNNER_LIB "/libg31_core.so.1", RUNNER_LIB "/libEGL.so.1",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
        write_fixture(bad[i]);
        CHECK(graphics_mode() < 0);
        CHECK(!unlink(bad[i]));
    }
    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); ++i) {
        CHECK(!unlink(files[i]));
        CHECK(graphics_mode() < 0);
        write_fixture(files[i]);
    }
    CHECK(!unlink("rt/lib/libEGL.so.1"));
    CHECK(!symlink("../../runner-lib/foreign", "rt/lib/libEGL.so.1"));
    write_fixture(RUNNER_LIB "/foreign");
    CHECK(graphics_mode() < 0);
    CHECK(!unlink("rt/lib/libEGL.so.1"));
    CHECK(!unlink(RUNNER_LIB "/foreign"));
    write_fixture("rt/lib/libEGL.so.1");
    CHECK(graphics_mode() == 1);
    const char *modes[] = {"TEST_PROBE=ok", "TEST_PROBE=ignore", "TEST_PROBE=extra", "TEST_PROBE=fail"};
    for (size_t i = 0; i < sizeof(modes) / sizeof(modes[0]); ++i) {
        const char *env[] = { G31_VENDOR, G31_ICD, modes[i], NULL };
        CHECK((verify_g31(env) == 0) == (i == 0));
    }
    const char *hangs[] = {
        "TEST_PROBE=silent", "TEST_PROBE=partial", "TEST_PROBE=closed", "TEST_PROBE=inherited",
    };
    for (size_t i = 0; i < sizeof(hangs) / sizeof(hangs[0]); ++i) {
        const char *env[] = { G31_VENDOR, G31_ICD, hangs[i], NULL };
        int64_t start = g31_monotonic_ms();
        CHECK(verify_g31(env) < 0);
        int64_t elapsed = g31_monotonic_ms() - start;
        CHECK(elapsed >= G31_VERIFY_TIMEOUT_MS - 5 && elapsed < 5000);
        CHECK(waitpid(-1, NULL, WNOHANG) == -1 && errno == ECHILD);
    }
    CHECK(!unlink(G31_PROBE));
    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); ++i) CHECK(!unlink(files[i]));
    CHECK(!rmdir("rt/share/doc/g31"));
    for (size_t i = sizeof(dirs) / sizeof(dirs[0]); i > 0; --i) CHECK(!rmdir(dirs[i-1]));
    CHECK(!chdir("/") && !rmdir(work));
    puts("Runtime graphics layout and verifier checks passed");
    return 0;
}
