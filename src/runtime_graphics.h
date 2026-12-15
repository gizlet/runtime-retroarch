/* Both the check helper and the application run after pivot_root.
 * Never inspect a host pathname or inherit a host loader selection here. */
#ifndef GIZLET_RUNNER_GRAPHICS_H
#define GIZLET_RUNNER_GRAPHICS_H

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define EGL_DIR CONTAINER_RUNTIME_1 "/share/glvnd/egl_vendor.d"
#define ICD_DIR CONTAINER_RUNTIME_1 "/share/vulkan/icd.d"
#define G31_PROBE CONTAINER_RUNTIME_1 "/bin/gizlet-gl-info"
#define G31_VENDOR "__EGL_VENDOR_LIBRARY_FILENAMES=" EGL_DIR "/50_g31.json"
#define G31_ICD "VK_DRIVER_FILES=" ICD_DIR "/g31_icd.json"

static int conflicting_driver(const char *name, int bundled) {
    static const char *const legacy[] = {
        "libEGL_mesa", "libGLX_mesa", "libGLX_g31", "libgallium",
        "libvulkan_lvp", "libvulkan_panfrost", "libgbm_mesa",
    };
    static const char *const system[] = {
        "libEGL", "libGLES", "libGLdispatch", "libgbm", "libg31_core", "libvulkan",
    };
    if (!strcmp(name, "dri") || !strcmp(name, "gbm")) return 1;
    for (size_t i = 0; i < sizeof(legacy) / sizeof(legacy[0]); ++i) {
        if (!strncmp(name, legacy[i], strlen(legacy[i]))) return 1;
    }
    if (bundled) {
        for (size_t i = 0; i < sizeof(system) / sizeof(system[0]); ++i) {
            if (!strncmp(name, system[i], strlen(system[i]))) return 1;
        }
    }
    return 0;
}

/* Fail closed on a dangling marker, unreadable parent or partial update.
 * libgbm, the loader and the info tool also exist on legacy systems. */
static int graphics_mode(void) {
    static const char *const files[] = {
        CONTAINER_RUNTIME_1 "/share/doc/g31/graphics.json",
        CONTAINER_RUNTIME_1 "/lib/libg31_core.so.1",
        CONTAINER_RUNTIME_1 "/lib/libEGL_g31.so.0",
        CONTAINER_RUNTIME_1 "/lib/libvulkan_g31.so",
        EGL_DIR "/50_g31.json", ICD_DIR "/g31_icd.json",
        CONTAINER_RUNTIME_1 "/lib/libgbm.so.1", G31_PROBE,
    };
    struct stat st;
    int found = 0;
    const size_t count = sizeof(files) / sizeof(files[0]);
    /* The last two entries are mandatory in G31 and shared with Mesa. */
    for (size_t i = 0; i < count - 2; ++i) {
        if (lstat(files[i], &st) == 0 || errno != ENOENT) found = 1;
    }
    if (!found && lstat(CONTAINER_RUNTIME_1 "/share/doc/g31", &st) < 0 && errno == ENOENT &&
        lstat(CONTAINER_RUNTIME_1 "/lib/libGLX_g31.so.0", &st) < 0 && errno == ENOENT)
        return 0;

    char root[PATH_MAX];
    if (!realpath(CONTAINER_RUNTIME_1, root)) return -1;
    const size_t root_len = strlen(root);
    for (size_t i = 0; i < count; ++i) {
        const char *file = files[i];
        char resolved[PATH_MAX];
        if (lstat(file, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0 ||
            !realpath(file, resolved) || strncmp(resolved, root, root_len) ||
            strcmp(file + strlen(CONTAINER_RUNTIME_1), resolved + root_len) ||
            access(file, R_OK)) {
            fprintf(stderr, "launch: invalid G31 runtime file %s\n", file);
            return -1;
        }
    }
    if (access(G31_PROBE, X_OK)) {
        perror("launch: G31 verifier");
        return -1;
    }

    /* Standard GLVND and loader SONAMEs are often symlinks. Resolve them
     * inside this mount before letting the dynamic loader search fallbacks. */
    static const char *const shared[] = {
        "libEGL.so.1", "libGLESv2.so.2", "libGLdispatch.so.0",
        "libdrm.so.2", "libvulkan.so.1",
    };
    for (size_t i = 0; i < sizeof(shared) / sizeof(shared[0]); ++i) {
        char path[PATH_MAX], real[PATH_MAX];
        int n = snprintf(path, sizeof(path), "%s/lib/%s", CONTAINER_RUNTIME_1, shared[i]);
        if (n < 0 || (size_t)n >= sizeof(path) || !realpath(path, real) ||
            strncmp(real, root, root_len) || strncmp(real + root_len, "/lib/", 5) ||
            stat(real, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0 || access(real, R_OK)) {
            fprintf(stderr, "launch: invalid G31 dependency %s\n", shared[i]);
            return -1;
        }
    }
    static const struct { const char *path, *only; int bundled; } dirs[] = {
        { EGL_DIR, "50_g31.json", 0 }, { ICD_DIR, "g31_icd.json", 0 },
        { CONTAINER_RUNTIME_1 "/lib", NULL, 0 }, { RUNNER_LIB, NULL, 1 },
    };
    for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); ++i) {
        DIR *dir = opendir(dirs[i].path);
        if (!dir) {
            perror(dirs[i].path);
            return -1;
        }
        errno = 0;
        const struct dirent *entry;
        while ((entry = readdir(dir))) {
            const char *name = entry->d_name;
            if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
            if (dirs[i].only ? strcmp(name, dirs[i].only) != 0
                             : conflicting_driver(name, dirs[i].bundled)) {
                fprintf(stderr, "launch: mixed G31 runtime at %s/%s\n", dirs[i].path, name);
                closedir(dir);
                return -1;
            }
        }
        const int failed = errno != 0;
        if (closedir(dir) || failed) return -1;
    }
    return 1;
}

#ifndef G31_VERIFY_TIMEOUT_MS
#define G31_VERIFY_TIMEOUT_MS 8000
#endif

static int64_t g31_monotonic_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts)) return -1;
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* Runtime 1 pins the six driver files and the generation manifest in
 * its info tool. Require an explicit acknowledgement as well as status,
 * since old tools may ignore unknown switches. No GL context is created. */
static int verify_g31(const char *const env[]) {
    const int64_t start = g31_monotonic_ms();
    if (start < 0) return -1;
    const int64_t deadline = start + G31_VERIFY_TIMEOUT_MS;
    int fds[2];
    if (pipe(fds)) return -1;
    if (fcntl(fds[0], F_SETFL, O_NONBLOCK)) {
        close(fds[0]);
        close(fds[1]);
        return -1;
    }
    pid_t pid = fork();
    if (pid == 0) {
        close(fds[0]);
        if (setpgid(0, 0)) _exit(126);
        if (dup2(fds[1], STDOUT_FILENO) < 0) _exit(126);
        if (fds[1] != STDOUT_FILENO) close(fds[1]);
        char *const argv[] = { G31_PROBE, "--g31-verify-payload", NULL };
        execve(G31_PROBE, argv, (char *const *)env);
        _exit(127);
    }
    close(fds[1]);
    if (pid < 0) { close(fds[0]); return -1; }
    static const char ok[] = "G31 payload: ok\n";
    char reply[sizeof(ok)];
    size_t used = 0;
    struct pollfd output = { .fd = fds[0], .events = POLLIN };
    int eof = 0, status;
    for (;;) {
        int64_t now = g31_monotonic_ms();
        if (now < 0 || now >= deadline) break;
        int remaining = (int)(deadline - now);
        if (!eof) {
            int ready = poll(&output, 1, remaining);
            if (ready < 0 && errno == EINTR) continue;
            if (ready <= 0 || !(output.revents & (POLLIN | POLLHUP))) break;
            ssize_t n = read(fds[0], reply + used, sizeof(reply) - used);
            if (n < 0 && (errno == EINTR || errno == EAGAIN)) continue;
            if (n < 0) break;
            used += (size_t)n;
            if (used == sizeof(reply)) break;
            eof = n == 0;
            continue;
        }
        /* EOF does not imply exit. Keep the same deadline for both. */
        pid_t done = waitpid(pid, &status, WNOHANG);
        if (done == pid) {
            close(fds[0]);
            return WIFEXITED(status) && WEXITSTATUS(status) == 0 &&
                   used == sizeof(ok) - 1 && !memcmp(reply, ok, used) ? 0 : -1;
        }
        if (done < 0) {
            if (errno == EINTR) continue;
            close(fds[0]);
            return -1;
        }
        if (poll(NULL, 0, remaining < 5 ? remaining : 5) < 0 && errno != EINTR) break;
    }
    /* Retain the child's PID until EOF so that its process group cannot
     * be reused if a descendant outlives it and holds the pipe open. */
    close(fds[0]);
    (void)kill(-pid, SIGKILL);
    (void)kill(pid, SIGKILL);
    while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
    return -1;
}
#endif
