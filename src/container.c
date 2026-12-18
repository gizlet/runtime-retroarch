#define _GNU_SOURCE

#include "container.h"
#include "input_cfg.h"

#ifndef __linux__

#include <stdio.h>

int run_retroarch_container(const RunConfig *cfg) {
    (void)cfg;
    fputs("launch: Linux namespaces are required to run RetroArch\n", stderr);
    return 1;
}

#else

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/capability.h>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/prctl.h>
#include <sys/signalfd.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifndef MS_NOSYMFOLLOW
#define MS_NOSYMFOLLOW 256
#endif

#ifndef PR_CAP_AMBIENT
#define PR_CAP_AMBIENT 47
#endif
#ifndef PR_CAP_AMBIENT_CLEAR_ALL
#define PR_CAP_AMBIENT_CLEAR_ALL 4
#endif

#define CONTAINER_RUNTIME_1 "/data/device/runtime/1"
#define CONTAINER_CONTENT_DIR "/run/content"
#define CONTAINER_SAVE_DIR "/save"
#define CONTAINER_RA_RUN_DIR "/run/retroarch"
#define CONTAINER_RA_SHARE "/usr/share/gizlet-retroarch"

typedef struct {
    int sfd;
    sigset_t orig_mask;
} SignalMonitor;

typedef struct {
    char *target;
    unsigned long flags;
    bool ro;
} MountEntry;

static bool is_dir(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static bool is_reg(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

__attribute__((format(printf, 3, 4)))
static bool fmt_path(char *buf, size_t cap, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, cap, fmt, ap);
    va_end(ap);
    return n >= 0 && (size_t)n < cap;
}

static int mkdir_p(const char *path, mode_t mode) {
    char buf[PATH_MAX];
    size_t len = strlen(path);
    if (len == 0 || len >= sizeof(buf)) return -1;
    memcpy(buf, path, len + 1);
    for (char *p = buf + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(buf, mode) != 0 && errno != EEXIST) return -1;
            *p = '/';
        }
    }
    if (mkdir(buf, mode) != 0 && errno != EEXIST) return -1;
    return 0;
}

static int copy_file_mode(const char *src, const char *dst, mode_t mode) {
    int in = open(src, O_RDONLY | O_CLOEXEC);
    if (in < 0) return -1;
    int out = open(dst, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, mode);
    if (out < 0) {
        close(in);
        return -1;
    }
    char buf[8192];
    ssize_t n;
    while ((n = read(in, buf, sizeof(buf))) > 0) {
        size_t off = 0;
        while (off < (size_t)n) {
            ssize_t w = write(out, buf + off, (size_t)n - off);
            if (w < 0) {
                if (errno == EINTR) continue;
                close(in);
                close(out);
                return -1;
            }
            off += (size_t)w;
        }
    }
    int saved = errno;
    close(in);
    if (close(out) != 0) return -1;
    if (n < 0) {
        errno = saved;
        return -1;
    }
    (void)chmod(dst, mode);
    return 0;
}

static int write_text_file(const char *path, const char *text) {
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    size_t len = strlen(text);
    size_t off = 0;
    while (off < len) {
        ssize_t w = write(fd, text + off, len - off);
        if (w < 0) {
            if (errno == EINTR) continue;
            int saved = errno;
            close(fd);
            errno = saved;
            return -1;
        }
        off += (size_t)w;
    }
    return close(fd);
}

static void unescape_mountinfo_path(const char *raw, char *out, size_t out_cap) {
    size_t oi = 0;
    for (size_t i = 0; raw[i] && oi + 1 < out_cap; i++) {
        if (raw[i] == '\\' && raw[i + 1] >= '0' && raw[i + 1] <= '3' &&
            raw[i + 2] >= '0' && raw[i + 2] <= '7' &&
            raw[i + 3] >= '0' && raw[i + 3] <= '7') {
            unsigned int v = (unsigned int)((raw[i + 1] - '0') << 6) |
                             (unsigned int)((raw[i + 2] - '0') << 3) |
                             (unsigned int)(raw[i + 3] - '0');
            out[oi++] = (char)v;
            i += 3;
        } else {
            out[oi++] = raw[i];
        }
    }
    out[oi] = '\0';
}

static bool is_initial_uid_map(const char *map) {
    unsigned long a = 0, b = 0, c = 0;
    char extra = '\0';
    return sscanf(map, " %lu %lu %lu %c", &a, &b, &c, &extra) == 3 &&
           a == 0 && b == 0 && c == 4294967295UL;
}

static bool is_in_user_namespace(void) {
    FILE *f = fopen("/proc/self/uid_map", "re");
    if (!f) return false;
    char buf[256] = "";
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';
    return !is_initial_uid_map(buf);
}

static unsigned long parse_vfs_flags(const char *opts, bool *is_ro) {
    unsigned long flags = 0;
    bool ro = false;
    bool has_noatime = false;
    bool has_relatime = false;
    char *copy = strdup(opts);
    if (!copy) {
        if (is_ro) *is_ro = false;
        return 0;
    }
    char *saveptr = NULL;
    for (char *tok = strtok_r(copy, ",", &saveptr); tok; tok = strtok_r(NULL, ",", &saveptr)) {
        if (strcmp(tok, "ro") == 0) ro = true;
        else if (strcmp(tok, "nosuid") == 0) flags |= MS_NOSUID;
        else if (strcmp(tok, "nodev") == 0) flags |= MS_NODEV;
        else if (strcmp(tok, "noexec") == 0) flags |= MS_NOEXEC;
        else if (strcmp(tok, "noatime") == 0) { flags |= MS_NOATIME; has_noatime = true; }
        else if (strcmp(tok, "nodiratime") == 0) flags |= MS_NODIRATIME;
        else if (strcmp(tok, "relatime") == 0) { flags |= MS_RELATIME; has_relatime = true; }
        else if (strcmp(tok, "nosymfollow") == 0) flags |= MS_NOSYMFOLLOW;
    }
    if (!has_noatime && !has_relatime) {
        flags |= MS_STRICTATIME;
    }
    free(copy);
    if (is_ro) *is_ro = ro;
    return flags;
}

static size_t collect_mount_subtree(const char *root, MountEntry *entries, size_t max_entries) {
    FILE *f = fopen("/proc/self/mountinfo", "re");
    if (!f) return 0;
    size_t root_len = strlen(root);
    size_t count = 0;
    char line[4096];
    while (fgets(line, sizeof(line), f)) {
        char *cols[8];
        int ncol = 0;
        char *p = line;
        while (ncol < 6) {
            cols[ncol++] = p;
            char *sp = strchr(p, ' ');
            if (!sp) break;
            *sp = '\0';
            p = sp + 1;
        }
        if (ncol < 6) continue;
        char target[PATH_MAX];
        unescape_mountinfo_path(cols[4], target, sizeof(target));
        bool match = (strcmp(target, root) == 0) ||
                     (strcmp(root, "/") != 0 &&
                      strncmp(target, root, root_len) == 0 &&
                      target[root_len] == '/');
        if (!match) continue;
        bool ro = false;
        unsigned long flags = parse_vfs_flags(cols[5], &ro);

        /* Deduplicate if stacked at same path, keeping latest flags. */
        bool updated = false;
        for (size_t i = 0; i < count; i++) {
            if (strcmp(entries[i].target, target) == 0) {
                entries[i].flags = flags;
                entries[i].ro = ro;
                updated = true;
                break;
            }
        }
        if (!updated && count < max_entries) {
            entries[count].target = strdup(target);
            entries[count].flags = flags;
            entries[count].ro = ro;
            if (entries[count].target) count++;
        }
    }
    fclose(f);
    return count;
}

static void free_mount_entries(MountEntry *entries, size_t count) {
    for (size_t i = 0; i < count; i++) {
        free(entries[i].target);
    }
}

static int compare_mount_depth_desc(const void *a, const void *b) {
    const MountEntry *ma = (const MountEntry *)a;
    const MountEntry *mb = (const MountEntry *)b;
    size_t la = strlen(ma->target);
    size_t lb = strlen(mb->target);
    if (la != lb) return (lb > la) ? 1 : -1;
    return strcmp(mb->target, ma->target);
}

static int remount_ro(const char *target, unsigned long extra_flags,
                      bool in_userns, bool allow_target_eperm) {
    MountEntry entries[256];
    size_t count = collect_mount_subtree(target, entries, 256);
    if (count == 0) {
        if (mount(NULL, target, NULL, MS_REMOUNT | MS_BIND | MS_RDONLY | extra_flags, NULL) != 0) {
            if (in_userns && allow_target_eperm && (errno == EPERM || errno == EACCES)) {
                return 0;
            }
            return -1;
        }
        return 0;
    }
    qsort(entries, count, sizeof(entries[0]), compare_mount_depth_desc);
    int rc = 0;
    int saved_errno = 0;
    for (size_t i = 0; i < count; i++) {
        if (mount(NULL, entries[i].target, NULL,
                  MS_REMOUNT | MS_BIND | MS_RDONLY | extra_flags | entries[i].flags, NULL) != 0) {
            bool is_perm = (errno == EPERM || errno == EACCES);
            bool is_submount = (strcmp(entries[i].target, target) != 0);
            if (in_userns && is_perm && (entries[i].ro || is_submount || allow_target_eperm)) {
                continue;
            }
            saved_errno = errno;
            rc = -1;
            break;
        }
    }
    free_mount_entries(entries, count);
    if (rc != 0) errno = saved_errno;
    return rc;
}

static int bind_ro(const char *src, const char *dst, unsigned long extra_flags, bool in_userns) {
    if (mount(src, dst, NULL, MS_BIND | MS_REC, NULL) != 0) return -1;
    return remount_ro(dst, extra_flags, in_userns, false);
}

static int bind_optional_dir(const char *host_path, const char *target, bool ro,
                             bool slave, unsigned long extra_ro_flags, bool in_userns) {
    if (!is_dir(host_path)) return 0;
    if (mkdir_p(target, 0755) != 0) return -1;
    if (mount(host_path, target, NULL, MS_BIND | MS_REC, NULL) != 0) {
        if (in_userns && (errno == EPERM || errno == EACCES || errno == ENOENT)) {
            return 0;
        }
        return -1;
    }
    if (slave) {
        if (mount(NULL, target, NULL, MS_REC | MS_SLAVE, NULL) != 0) return -1;
    }
    if (ro) {
        if (remount_ro(target, extra_ro_flags, in_userns, true) != 0) return -1;
    }
    return 0;
}

static int mount_squashfs_ro(const char *sqfs, const char *target) {
    const char *mount_bin = access("/bin/mount", X_OK) == 0 ? "/bin/mount" :
                            access("/usr/bin/mount", X_OK) == 0 ? "/usr/bin/mount" : "mount";
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        execlp(mount_bin, mount_bin, "-t", "squashfs", "-o", "loop,ro,nodev,nosuid",
               sqfs, target, (char *)NULL);
        _exit(127);
    }
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        errno = EIO;
        return -1;
    }
    return 0;
}

static int populate_runtime_1_symlinks(const char *host_rt1_lib, const char *dst_lib_dir) {
    if (mkdir_p(dst_lib_dir, 0755) != 0) return -1;
    DIR *d = opendir(host_rt1_lib);
    if (!d) return -1;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (!strstr(ent->d_name, ".so")) continue;
        char link_path[PATH_MAX];
        char target_path[PATH_MAX];
        if (snprintf(link_path, sizeof(link_path), "%s/%s", dst_lib_dir, ent->d_name) >= (int)sizeof(link_path) ||
            snprintf(target_path, sizeof(target_path), "%s/lib/%s", CONTAINER_RUNTIME_1, ent->d_name) >= (int)sizeof(target_path)) {
            closedir(d);
            errno = ENAMETOOLONG;
            return -1;
        }
        if (symlink(target_path, link_path) != 0 && errno != EEXIST) {
            int saved = errno;
            closedir(d);
            errno = saved;
            return -1;
        }
    }
    closedir(d);
    return 0;
}

static int signal_monitor_init(SignalMonitor *m) {
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGTERM);
    sigaddset(&mask, SIGINT);
    sigaddset(&mask, SIGCHLD);
    if (sigprocmask(SIG_BLOCK, &mask, &m->orig_mask) != 0) return -1;
    m->sfd = signalfd(-1, &mask, SFD_CLOEXEC | SFD_NONBLOCK);
    if (m->sfd < 0) {
        int saved = errno;
        (void)sigprocmask(SIG_SETMASK, &m->orig_mask, NULL);
        errno = saved;
        return -1;
    }
    return 0;
}

static void signal_monitor_close(SignalMonitor *m) {
    if (m->sfd >= 0) {
        close(m->sfd);
        m->sfd = -1;
    }
    (void)sigprocmask(SIG_SETMASK, &m->orig_mask, NULL);
}

static int signal_monitor_wait(SignalMonitor *m, int timeout_ms) {
    struct pollfd pfd = {.fd = m->sfd, .events = POLLIN, .revents = 0};
    int rc = poll(&pfd, 1, timeout_ms);
    if (rc <= 0) return 0;
    struct signalfd_siginfo info;
    ssize_t n = read(m->sfd, &info, sizeof(info));
    if (n == (ssize_t)sizeof(info)) return (int)info.ssi_signo;
    return 0;
}

static int pivot_into_root(const char *staging_root) {
    if (chdir(staging_root) != 0) return -1;
    if (syscall(SYS_pivot_root, ".", ".") == 0) {
        if (umount2(".", MNT_DETACH) != 0) return -1;
        if (chdir("/") != 0) return -1;
        return 0;
    }
    if (chroot(".") != 0) return -1;
    if (chdir("/") != 0) return -1;
    return 0;
}

static bool reap_zombies_and_check_empty(void) {
    for (;;) {
        int status = 0;
        pid_t rc = waitpid(-1, &status, WNOHANG);
        if (rc > 0) continue;
        if (rc == 0) return false;
        if (errno == EINTR) continue;
        return errno == ECHILD;
    }
}

static void signal_namespace_processes(pid_t child_pid, int sig) {
    if (child_pid > 1) (void)kill(-child_pid, sig);
    /* As PID 1 of our private CLONE_NEWPID namespace, kill(-1, sig) reaches
     * every descendant (including setsid() helpers) without reading /proc. */
    if (getpid() == 1) (void)kill(-1, sig);
}

static void terminate_namespace_tree(pid_t child_pid) {
    signal_namespace_processes(child_pid, SIGTERM);

    struct timespec start;
    clock_gettime(CLOCK_MONOTONIC, &start);
    for (;;) {
        if (reap_zombies_and_check_empty()) return;
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        long elapsed_ms = (now.tv_sec - start.tv_sec) * 1000L +
                          (now.tv_nsec - start.tv_nsec) / 1000000L;
        if (elapsed_ms >= 3000) break;
        struct timespec slp = {.tv_sec = 0, .tv_nsec = 25000000L};
        nanosleep(&slp, NULL);
    }

    signal_namespace_processes(child_pid, SIGKILL);
    struct timespec kill_start;
    clock_gettime(CLOCK_MONOTONIC, &kill_start);
    for (;;) {
        if (reap_zombies_and_check_empty()) return;
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        long elapsed_ms = (now.tv_sec - kill_start.tv_sec) * 1000L +
                          (now.tv_nsec - kill_start.tv_nsec) / 1000000L;
        if (elapsed_ms >= 250) break;
        struct timespec slp = {.tv_sec = 0, .tv_nsec = 10000000L};
        nanosleep(&slp, NULL);
    }
    (void)reap_zombies_and_check_empty();
}

static int wait_status_to_code(int status) {
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return 1;
}

static void drop_child_caps(bool userns_mode) {
    (void)prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
    if (!userns_mode) return;

    (void)prctl(PR_CAP_AMBIENT, PR_CAP_AMBIENT_CLEAR_ALL, 0, 0, 0);
    for (int cap = 0; cap < 64; cap++) {
        (void)prctl(PR_CAPBSET_DROP, cap, 0, 0, 0);
    }
    struct __user_cap_header_struct hdr = {.version = _LINUX_CAPABILITY_VERSION_3, .pid = 0};
    struct __user_cap_data_struct data[2];
    memset(data, 0, sizeof(data));
    (void)syscall(SYS_capset, &hdr, data);
}

static bool find_runner_sqfs(char out[PATH_MAX]) {
    char exe[PATH_MAX];
    ssize_t len = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (len <= 0 || (size_t)len >= sizeof(exe)) return false;
    exe[len] = '\0';

    char *slash = strrchr(exe, '/');
    if (!slash) return false;
    *slash = '\0';
    if (snprintf(out, PATH_MAX, "%s/runtime.sqfs", exe) < PATH_MAX && is_reg(out)) {
        return true;
    }
    slash = strrchr(exe, '/');
    if (slash) {
        *slash = '\0';
        if (snprintf(out, PATH_MAX, "%s/runtime.sqfs", exe) < PATH_MAX && is_reg(out)) {
            return true;
        }
    }
    return false;
}

static bool resolve_runtime_1(const char *override, char out[PATH_MAX]) {
    const char *candidates[4] = {
        override,
        "/run/gizlet-ota-runtime",
        "/data/device/runtime/1-current",
        "/data/device/runtime/1",
    };
    for (size_t i = 0; i < 4; i++) {
        const char *cand = candidates[i];
        if (!cand || !cand[0]) continue;
        if (!is_dir(cand)) continue;
        if (!realpath(cand, out)) continue;
        char ld_path[PATH_MAX];
        if (snprintf(ld_path, sizeof(ld_path), "%s/lib/ld-linux-aarch64.so.1", out) < PATH_MAX &&
            is_reg(ld_path)) {
            return true;
        }
        if (override && i == 0) return false;
    }
    return false;
}

static void remove_session_dir(const char *session_dir) {
    MountEntry entries[32];
    size_t n = collect_mount_subtree(session_dir, entries, 32);
    free_mount_entries(entries, n);
    if (n > 0) return;

    char root_sub[PATH_MAX];
    char ra_sub[PATH_MAX];
    char ra_auto[PATH_MAX];
    char launch_cfg[PATH_MAX];
    char r36_cfg[PATH_MAX];
    if (snprintf(root_sub, sizeof(root_sub), "%s/root", session_dir) < PATH_MAX) {
        (void)rmdir(root_sub);
    }
    if (snprintf(ra_auto, sizeof(ra_auto), "%s/input/autoconfig", session_dir) < PATH_MAX &&
        snprintf(r36_cfg, sizeof(r36_cfg), "%s/r36s_Gamepad.cfg", ra_auto) < PATH_MAX) {
        (void)unlink(r36_cfg);
        (void)rmdir(ra_auto);
    }
    if (snprintf(ra_sub, sizeof(ra_sub), "%s/input", session_dir) < PATH_MAX &&
        snprintf(launch_cfg, sizeof(launch_cfg), "%s/launch.cfg", ra_sub) < PATH_MAX) {
        (void)unlink(launch_cfg);
        (void)rmdir(ra_sub);
    }
    (void)rmdir(session_dir);
}

static int stage_optional_host_cfg(const char *host_or_container_path,
                                   const char *staging_ra_dir,
                                   int idx, char out_container_path[PATH_MAX]) {
    if (strncmp(host_or_container_path, "/save/", 6) == 0 ||
        strncmp(host_or_container_path, "/run/", 5) == 0 ||
        strncmp(host_or_container_path, "/usr/", 5) == 0) {
        snprintf(out_container_path, PATH_MAX, "%s", host_or_container_path);
        return 0;
    }
    if (!is_reg(host_or_container_path)) {
        snprintf(out_container_path, PATH_MAX, "%s", host_or_container_path);
        return 0;
    }
    char dst[PATH_MAX];
    if (snprintf(dst, sizeof(dst), "%s/extra_%d.cfg", staging_ra_dir, idx) >= PATH_MAX ||
        snprintf(out_container_path, PATH_MAX, "%s/extra_%d.cfg", CONTAINER_RA_RUN_DIR, idx) >= PATH_MAX) {
        return -1;
    }
    return copy_file_mode(host_or_container_path, dst, 0600);
}

typedef struct {
    const RunConfig *cfg;
    const char *staging_root;
    const char *runtime_1;
    const char *runner_root;
    const char *runner_sqfs;
    const char *input_sh;
    bool userns_mode;
    int parent_liveness_fd;
    SignalMonitor *signals;
} SupervisorCtx;

static void prepare_save_dir(void) {
    static const char *const DIRS[] = {
        "/save/saves", "/save/states", "/save/system", "/save/screenshots",
        "/save/playlists", "/save/config", "/save/remaps", "/save/cheats",
        "/save/recordings", "/save/thumbnails", "/save/logs",
        "/save/.config", "/save/.local", "/save/.local/share", "/save/.local/state",
    };
    for (size_t i = 0; i < sizeof(DIRS) / sizeof(DIRS[0]); i++) {
        (void)mkdir_p(DIRS[i], 0755);
    }
    if (!is_reg("/save/retroarch.cfg") && is_reg(CONTAINER_RA_SHARE "/defaults.cfg")) {
        (void)copy_file_mode(CONTAINER_RA_SHARE "/defaults.cfg", "/save/retroarch.cfg", 0644);
    }
}

static int run_pid1_supervisor(const SupervisorCtx *ctx) {
    if (prctl(PR_SET_PDEATHSIG, SIGTERM) != 0) {
        fprintf(stderr, "launch: prctl(PR_SET_PDEATHSIG): %s\n", strerror(errno));
        return 1;
    }
    struct pollfd pfd = {.fd = ctx->parent_liveness_fd, .events = 0, .revents = 0};
    if (poll(&pfd, 1, 0) < 0 || (pfd.revents & (POLLHUP | POLLERR | POLLNVAL)) != 0) {
        return 1;
    }
    close(ctx->parent_liveness_fd);

    if (unshare(CLONE_NEWNS) != 0) {
        fprintf(stderr, "launch: unshare(CLONE_NEWNS): %s\n", strerror(errno));
        return 1;
    }
    if (mount(NULL, "/", NULL, MS_REC | MS_SLAVE, NULL) != 0) {
        fprintf(stderr, "launch: make mounts slave: %s\n", strerror(errno));
        return 1;
    }

    if (ctx->runner_root) {
        if (bind_ro(ctx->runner_root, ctx->staging_root, MS_NOSUID | MS_NODEV, ctx->userns_mode) != 0) {
            fprintf(stderr, "launch: bind runner root %s: %s\n", ctx->runner_root, strerror(errno));
            return 1;
        }
    } else if (ctx->runner_sqfs) {
        if (mount_squashfs_ro(ctx->runner_sqfs, ctx->staging_root) != 0) {
            fprintf(stderr, "launch: mount squashfs %s: %s\n", ctx->runner_sqfs, strerror(errno));
            return 1;
        }
    } else {
        fputs("launch: missing runner rootfs\n", stderr);
        return 1;
    }

    static const struct {
        const char *rel;
        const char *opts;
        unsigned long flags;
    } TMPFS_MOUNTS[] = {
        {"tmp", "mode=1777", MS_NOSUID | MS_NODEV},
        {"run", "mode=0755", MS_NOSUID | MS_NODEV},
        {"lib", "mode=0755", MS_NOSUID | MS_NODEV},
        {"dev", "mode=0755", MS_NOSUID},
    };
    char path[PATH_MAX];
    for (size_t i = 0; i < sizeof(TMPFS_MOUNTS) / sizeof(TMPFS_MOUNTS[0]); i++) {
        if (!fmt_path(path, sizeof(path), "%s/%s", ctx->staging_root, TMPFS_MOUNTS[i].rel) ||
            mkdir_p(path, 0755) != 0 ||
            mount("tmpfs", path, "tmpfs", TMPFS_MOUNTS[i].flags, TMPFS_MOUNTS[i].opts) != 0) {
            fprintf(stderr, "launch: mount tmpfs %s: %s\n", path, strerror(errno));
            return 1;
        }
    }

    if (!fmt_path(path, sizeof(path), "%s/proc", ctx->staging_root) || mkdir_p(path, 0755) != 0) {
        return 1;
    }
    if (mount("proc", path, "proc", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL) != 0) {
        if (mount("/proc", path, NULL, MS_BIND | MS_REC, NULL) != 0) {
            fprintf(stderr, "launch: mount /proc: %s\n", strerror(errno));
            return 1;
        }
    }

    if (is_dir("/sys")) {
        if (!fmt_path(path, sizeof(path), "%s/sys", ctx->staging_root) ||
            bind_optional_dir("/sys", path, true, false, MS_NOSUID | MS_NODEV | MS_NOEXEC, ctx->userns_mode) != 0) {
            fprintf(stderr, "launch: bind /sys: %s\n", strerror(errno));
            return 1;
        }
    }

    static const char *const DEV_NODES[] = {"null", "zero", "random", "urandom", "full", "tty"};
    for (size_t i = 0; i < sizeof(DEV_NODES) / sizeof(DEV_NODES[0]); i++) {
        char host_dev[64];
        if (!fmt_path(host_dev, sizeof(host_dev), "/dev/%s", DEV_NODES[i])) continue;
        struct stat st;
        if (stat(host_dev, &st) != 0) continue;
        if (!fmt_path(path, sizeof(path), "%s/dev/%s", ctx->staging_root, DEV_NODES[i])) continue;
        int fd = open(path, O_WRONLY | O_CREAT | O_CLOEXEC, 0666);
        if (fd < 0) continue;
        close(fd);
        if (mount(host_dev, path, NULL, MS_BIND, NULL) != 0 && strcmp(DEV_NODES[i], "tty") != 0) {
            fprintf(stderr, "launch: bind %s: %s\n", host_dev, strerror(errno));
            return 1;
        }
    }
    if (!fmt_path(path, sizeof(path), "%s/dev/shm", ctx->staging_root) ||
        mkdir_p(path, 01777) != 0 ||
        mount("shm", path, "tmpfs", MS_NOSUID | MS_NODEV, "mode=1777") != 0) {
        fprintf(stderr, "launch: mount /dev/shm: %s\n", strerror(errno));
        return 1;
    }
    if (fmt_path(path, sizeof(path), "%s/dev/fd", ctx->staging_root)) {
        (void)symlink("/proc/self/fd", path);
    }

    static const char *const OPT_DEV_DIRS[] = {"/dev/dri", "/dev/input", "/dev/snd", "/run/udev"};
    for (size_t i = 0; i < sizeof(OPT_DEV_DIRS) / sizeof(OPT_DEV_DIRS[0]); i++) {
        if (!fmt_path(path, sizeof(path), "%s%s", ctx->staging_root, OPT_DEV_DIRS[i]) ||
            bind_optional_dir(OPT_DEV_DIRS[i], path, true, true, MS_NOSUID | MS_NOEXEC, ctx->userns_mode) != 0) {
            fprintf(stderr, "launch: bind %s: %s\n", OPT_DEV_DIRS[i], strerror(errno));
            return 1;
        }
    }

    if (!fmt_path(path, sizeof(path), "%s/run/pipewire", ctx->staging_root) ||
        bind_optional_dir("/run/pipewire", path, true, true,
                          MS_NOSUID | MS_NODEV | MS_NOEXEC, ctx->userns_mode) != 0) {
        fprintf(stderr, "launch: bind /run/pipewire: %s\n", strerror(errno));
        return 1;
    }

    if (fmt_path(path, sizeof(path), "%s/etc/asound.conf", ctx->staging_root) &&
        is_reg("/etc/asound.conf") && is_reg(path)) {
        if (mount("/etc/asound.conf", path, NULL, MS_BIND, NULL) == 0) {
            (void)remount_ro(path, MS_NOSUID | MS_NODEV, ctx->userns_mode, true);
        }
    }

    if (!fmt_path(path, sizeof(path), "%s%s", ctx->staging_root, CONTAINER_RUNTIME_1) ||
        mkdir_p(path, 0755) != 0 ||
        bind_ro(ctx->runtime_1, path, MS_NOSUID | MS_NODEV, ctx->userns_mode) != 0) {
        fprintf(stderr, "launch: bind Runtime 1 %s: %s\n", ctx->runtime_1, strerror(errno));
        return 1;
    }

    char ld_src[PATH_MAX];
    char ld_dst[PATH_MAX];
    if (!fmt_path(ld_src, sizeof(ld_src), "%s/lib/ld-linux-aarch64.so.1", ctx->runtime_1) ||
        !fmt_path(ld_dst, sizeof(ld_dst), "%s/lib/ld-linux-aarch64.so.1", ctx->staging_root)) {
        fputs("launch: loader path too long\n", stderr);
        return 1;
    }
    int ld_fd = open(ld_dst, O_WRONLY | O_CREAT | O_CLOEXEC, 0755);
    if (ld_fd < 0) {
        fprintf(stderr, "launch: create %s: %s\n", ld_dst, strerror(errno));
        return 1;
    }
    close(ld_fd);
    if (mount(ld_src, ld_dst, NULL, MS_BIND, NULL) != 0 ||
        remount_ro(ld_dst, MS_NOSUID | MS_NODEV, ctx->userns_mode, false) != 0) {
        fprintf(stderr, "launch: bind loader %s: %s\n", ld_src, strerror(errno));
        return 1;
    }

    char rt1_lib[PATH_MAX];
    char dst_gnu_lib[PATH_MAX];
    if (!fmt_path(rt1_lib, sizeof(rt1_lib), "%s/lib", ctx->runtime_1) ||
        !fmt_path(dst_gnu_lib, sizeof(dst_gnu_lib), "%s/lib/aarch64-linux-gnu", ctx->staging_root) ||
        populate_runtime_1_symlinks(rt1_lib, dst_gnu_lib) != 0) {
        fprintf(stderr, "launch: populate Runtime 1 symlinks: %s\n", strerror(errno));
        return 1;
    }

    if (!fmt_path(path, sizeof(path), "%s%s", ctx->staging_root, CONTAINER_CONTENT_DIR) ||
        mkdir_p(path, 0755) != 0 ||
        bind_ro(ctx->cfg->dir, path, MS_NOSUID | MS_NODEV, ctx->userns_mode) != 0) {
        fprintf(stderr, "launch: bind content %s: %s\n", ctx->cfg->dir, strerror(errno));
        return 1;
    }

    if (!fmt_path(path, sizeof(path), "%s%s", ctx->staging_root, CONTAINER_SAVE_DIR) ||
        mkdir_p(path, 0755) != 0 ||
        mount(ctx->cfg->save, path, NULL, MS_BIND, NULL) != 0) {
        fprintf(stderr, "launch: bind save %s: %s\n", ctx->cfg->save, strerror(errno));
        return 1;
    }

    char staging_ra[PATH_MAX];
    if (!fmt_path(staging_ra, sizeof(staging_ra), "%s%s", ctx->staging_root, CONTAINER_RA_RUN_DIR) ||
        mkdir_p(staging_ra, 0700) != 0) {
        fprintf(stderr, "launch: mkdir %s: %s\n", staging_ra, strerror(errno));
        return 1;
    }
    char err[512];
    if (write_retroarch_input_cfg(ctx->input_sh, staging_ra, CONTAINER_CONTENT_DIR, err, sizeof(err)) != 0) {
        fprintf(stderr, "launch: %s\n", err);
        return 1;
    }

    /* Translate any host-side --config / --appendconfig overrides before pivot_root. */
    const char *custom_config = NULL;
    char custom_config_buf[PATH_MAX];
    char append_list[PATH_MAX * 2];
    snprintf(append_list, sizeof(append_list), "%s/gizlet.cfg|%s/launch.cfg",
             CONTAINER_RA_SHARE, CONTAINER_RA_RUN_DIR);
    const char *extra_argv[MAX_PASS_ARGS];
    size_t extra_argc = 0;
    int staged_idx = 0;
    for (size_t i = 0; i < ctx->cfg->pass_count; i++) {
        const char *a = ctx->cfg->pass_args[i];
        const char *val = NULL;
        if (strcmp(a, "--config") == 0 && i + 1 < ctx->cfg->pass_count) {
            val = ctx->cfg->pass_args[++i];
            if (stage_optional_host_cfg(val, staging_ra, staged_idx++, custom_config_buf) != 0) {
                fprintf(stderr, "launch: failed staging config %s\n", val);
                return 1;
            }
            custom_config = custom_config_buf;
        } else if (strncmp(a, "--config=", 9) == 0) {
            val = a + 9;
            if (stage_optional_host_cfg(val, staging_ra, staged_idx++, custom_config_buf) != 0) {
                fprintf(stderr, "launch: failed staging config %s\n", val);
                return 1;
            }
            custom_config = custom_config_buf;
        } else if ((strcmp(a, "--appendconfig") == 0 && i + 1 < ctx->cfg->pass_count) ||
                   strncmp(a, "--appendconfig=", 15) == 0) {
            val = (strcmp(a, "--appendconfig") == 0) ? ctx->cfg->pass_args[++i] : (a + 15);
            char *copy = strdup(val);
            if (!copy) return 1;
            char *sp = NULL;
            for (char *tok = strtok_r(copy, "|", &sp); tok; tok = strtok_r(NULL, "|", &sp)) {
                char mapped[PATH_MAX];
                if (stage_optional_host_cfg(tok, staging_ra, staged_idx++, mapped) != 0) {
                    fprintf(stderr, "launch: failed staging appendconfig %s\n", tok);
                    free(copy);
                    return 1;
                }
                if (strlen(append_list) + 1 + strlen(mapped) < sizeof(append_list)) {
                    strcat(append_list, "|");
                    strcat(append_list, mapped);
                }
            }
            free(copy);
        } else {
            extra_argv[extra_argc++] = a;
        }
    }

    char rt1_fonts[PATH_MAX];
    bool has_fonts = fmt_path(rt1_fonts, sizeof(rt1_fonts), "%s/share/fonts", ctx->runtime_1) &&
                     is_dir(rt1_fonts);

    if (pivot_into_root(ctx->staging_root) != 0) {
        fprintf(stderr, "launch: pivot_root failed: %s\n", strerror(errno));
        return 1;
    }

    prepare_save_dir();
    (void)mkdir_p("/tmp/retroarch-cache/mesa", 0755);

    int pending = signal_monitor_wait(ctx->signals, 0);
    if (pending == SIGTERM || pending == SIGINT) {
        return 128 + pending;
    }

    pid_t ra_pid = fork();
    if (ra_pid < 0) {
        fprintf(stderr, "launch: fork retroarch: %s\n", strerror(errno));
        return 1;
    }
    if (ra_pid == 0) {
        signal_monitor_close(ctx->signals);
        (void)setpgid(0, 0);
        (void)prctl(PR_SET_PDEATHSIG, SIGTERM);
        drop_child_caps(ctx->userns_mode);
        if (chdir(CONTAINER_SAVE_DIR) != 0) _exit(127);

        char content_entry[PATH_MAX];
        if (!fmt_path(content_entry, sizeof(content_entry), "%s/%s",
                      CONTAINER_CONTENT_DIR, ctx->cfg->entry)) {
            _exit(127);
        }

        const char *argv[MAX_PASS_ARGS + 16];
        size_t ac = 0;
        argv[ac++] = "/usr/bin/retroarch";
        argv[ac++] = "--config";
        argv[ac++] = custom_config ? custom_config : "/save/retroarch.cfg";
        argv[ac++] = "--appendconfig";
        argv[ac++] = append_list;
        argv[ac++] = "-L";
        argv[ac++] = ctx->cfg->core_so;
        for (size_t i = 0; i < extra_argc; i++) {
            argv[ac++] = extra_argv[i];
        }
        argv[ac++] = content_entry;
        argv[ac] = NULL;

        char env_app_id[256] = "";
        char env_lang[128] = "";
        const char *envp[40];
        size_t ec = 0;
        envp[ec++] = "PATH=/usr/sbin:/usr/bin:/sbin:/bin";
        envp[ec++] = "TERM=linux";
        envp[ec++] = "LANG=C.UTF-8";
        envp[ec++] = "HOME=" CONTAINER_SAVE_DIR;
        envp[ec++] = "XDG_CONFIG_HOME=" CONTAINER_SAVE_DIR "/.config";
        envp[ec++] = "XDG_DATA_HOME=" CONTAINER_SAVE_DIR "/.local/share";
        envp[ec++] = "XDG_STATE_HOME=" CONTAINER_SAVE_DIR "/.local/state";
        envp[ec++] = "XDG_CACHE_HOME=/tmp/retroarch-cache";
        envp[ec++] = "MESA_SHADER_CACHE_DIR=/tmp/retroarch-cache/mesa";
        envp[ec++] = "GIZLET_SAVE_DIR=" CONTAINER_SAVE_DIR;
        envp[ec++] = "GIZLET_RUNTIME_1=" CONTAINER_RUNTIME_1;
        envp[ec++] = "LD_LIBRARY_PATH=" CONTAINER_RUNTIME_1 "/lib:/usr/lib/aarch64-linux-gnu:/lib/aarch64-linux-gnu";
        envp[ec++] = "__EGL_VENDOR_LIBRARY_DIRS=" CONTAINER_RUNTIME_1 "/share/glvnd/egl_vendor.d";
        envp[ec++] = "LIBGL_DRIVERS_PATH=" CONTAINER_RUNTIME_1 "/lib/dri";
        envp[ec++] = "GBM_BACKENDS_PATH=" CONTAINER_RUNTIME_1 "/lib/gbm";
        envp[ec++] = "ALSA_CONFIG_DIR=" CONTAINER_RUNTIME_1 "/share/alsa";
        envp[ec++] = "ALSA_CONFIG_PATH=" CONTAINER_RUNTIME_1 "/share/alsa/alsa.conf";
        envp[ec++] = "PIPEWIRE_RUNTIME_DIR=/run/pipewire";
        envp[ec++] = "PIPEWIRE_CONFIG_DIR=" CONTAINER_RUNTIME_1 "/share/pipewire";
        envp[ec++] = "PIPEWIRE_MODULE_DIR=" CONTAINER_RUNTIME_1 "/lib/pipewire-0.3";
        envp[ec++] = "SPA_PLUGIN_DIR=" CONTAINER_RUNTIME_1 "/lib/spa-0.2";
        if (has_fonts) {
            envp[ec++] = "GIZLET_FONT_DIR=" CONTAINER_RUNTIME_1 "/share/fonts";
        }
        if (ctx->cfg->env.app_id &&
            fmt_path(env_app_id, sizeof(env_app_id), "GIZLET_APP_ID=%s", ctx->cfg->env.app_id)) {
            envp[ec++] = env_app_id;
        }
        if (ctx->cfg->env.lang &&
            fmt_path(env_lang, sizeof(env_lang), "GIZLET_LANG=%s", ctx->cfg->env.lang)) {
            envp[ec++] = env_lang;
        }
        envp[ec] = NULL;

        execve("/usr/bin/retroarch", (char *const *)argv, (char *const *)envp);
        fprintf(stderr, "launch: exec /usr/bin/retroarch: %s\n", strerror(errno));
        _exit(127);
    }

    (void)setpgid(ra_pid, ra_pid);

    for (;;) {
        int status = 0;
        for (;;) {
            pid_t waited = waitpid(-1, &status, WNOHANG);
            if (waited <= 0) break;
            if (waited == ra_pid) {
                int code = wait_status_to_code(status);
                terminate_namespace_tree(ra_pid);
                return code;
            }
        }
        int sig = signal_monitor_wait(ctx->signals, -1);
        if (sig == SIGTERM || sig == SIGINT) {
            terminate_namespace_tree(ra_pid);
            return 128 + sig;
        }
    }
}

int run_retroarch_container(const RunConfig *cfg) {
    if (!is_dir(cfg->dir)) {
        fprintf(stderr, "launch: content directory does not exist: %s\n", cfg->dir);
        return 1;
    }
    char canon_dir[PATH_MAX];
    if (!realpath(cfg->dir, canon_dir)) {
        fprintf(stderr, "launch: canonicalize %s: %s\n", cfg->dir, strerror(errno));
        return 1;
    }
    char host_entry[PATH_MAX];
    if (snprintf(host_entry, sizeof(host_entry), "%s/%s", canon_dir, cfg->entry) >= PATH_MAX ||
        !is_reg(host_entry)) {
        fprintf(stderr, "launch: entry file does not exist: %s/%s\n", canon_dir, cfg->entry);
        return 1;
    }

    if (mkdir_p(cfg->save, 0755) != 0) {
        fprintf(stderr, "launch: create save dir %s: %s\n", cfg->save, strerror(errno));
        return 1;
    }
    char canon_save[PATH_MAX];
    if (!realpath(cfg->save, canon_save)) {
        fprintf(stderr, "launch: canonicalize %s: %s\n", cfg->save, strerror(errno));
        return 1;
    }

    char canon_rt1[PATH_MAX];
    if (!resolve_runtime_1(cfg->env.runtime_1, canon_rt1)) {
        fprintf(stderr, "launch: Gizlet Runtime 1 with lib/ld-linux-aarch64.so.1 not found\n");
        return 1;
    }

    bool is_root = (geteuid() == 0);
    bool has_runner_root = false;
    char canon_runner_root[PATH_MAX];
    char runner_sqfs[PATH_MAX];
    if (cfg->env.runner_root) {
        if (!is_dir(cfg->env.runner_root) || !realpath(cfg->env.runner_root, canon_runner_root)) {
            fprintf(stderr, "launch: GIZLET_RUNNER_ROOT is not a directory: %s\n", cfg->env.runner_root);
            return 1;
        }
        char ra_bin[PATH_MAX];
        if (snprintf(ra_bin, sizeof(ra_bin), "%s/usr/bin/retroarch", canon_runner_root) >= PATH_MAX ||
            !is_reg(ra_bin)) {
            fprintf(stderr, "launch: runner root %s lacks usr/bin/retroarch\n", canon_runner_root);
            return 1;
        }
        has_runner_root = true;
    } else if (is_root) {
        if (!find_runner_sqfs(runner_sqfs)) {
            fputs("launch: cannot find GIZLET_RUNNER_ROOT or runtime.sqfs beside bin/launch\n", stderr);
            return 1;
        }
    } else {
        fputs("launch: GIZLET_RUNNER_ROOT (or GIZLET_ROOTFS) must be set when running without root\n", stderr);
        return 1;
    }

    char err[512];
    char *input_sh = NULL;
    if (resolve_gizlet_input_sh(&input_sh, err, sizeof(err)) != 0) {
        fprintf(stderr, "launch: %s\n", err);
        return 1;
    }

    const char *base_cands[4] = {"/run", getenv("TMPDIR"), "/tmp", "/var/tmp"};
    char base_tmp[PATH_MAX] = "";
    size_t save_len = strlen(canon_save);
    size_t dir_len = strlen(canon_dir);
    for (size_t i = 0; i < 4; i++) {
        const char *cand = base_cands[i];
        if (!cand || !cand[0] || !is_dir(cand) || access(cand, W_OK | X_OK) != 0) continue;
        char resolved_base[PATH_MAX];
        if (!realpath(cand, resolved_base)) continue;
        bool inside_save = (strcmp(resolved_base, canon_save) == 0 ||
                            (strncmp(resolved_base, canon_save, save_len) == 0 && resolved_base[save_len] == '/'));
        bool inside_dir = (strcmp(resolved_base, canon_dir) == 0 ||
                           (strncmp(resolved_base, canon_dir, dir_len) == 0 && resolved_base[dir_len] == '/'));
        if (inside_save || inside_dir) continue;
        snprintf(base_tmp, sizeof(base_tmp), "%s", resolved_base);
        break;
    }
    if (!base_tmp[0]) {
        fputs("launch: cannot find writable staging directory outside save/content directories\n", stderr);
        free(input_sh);
        return 1;
    }
    char session_tmpl[PATH_MAX];
    if (snprintf(session_tmpl, sizeof(session_tmpl), "%s/gizlet-ra.XXXXXX", base_tmp) >= PATH_MAX) {
        free(input_sh);
        return 1;
    }
    char *session_dir = mkdtemp(session_tmpl);
    if (!session_dir) {
        fprintf(stderr, "launch: mkdtemp in %s: %s\n", base_tmp, strerror(errno));
        free(input_sh);
        return 1;
    }
    char staging_root[PATH_MAX];
    if (!fmt_path(staging_root, sizeof(staging_root), "%s/root", session_dir) ||
        mkdir(staging_root, 0755) != 0) {
        fprintf(stderr, "launch: mkdir %s: %s\n", staging_root, strerror(errno));
        remove_session_dir(session_dir);
        free(input_sh);
        return 1;
    }

    bool need_userns = !is_root;
    bool userns_mode = need_userns || is_in_user_namespace();
    if (need_userns) {
        uid_t uid = geteuid();
        gid_t gid = getegid();
        if (unshare(CLONE_NEWUSER | CLONE_NEWPID) != 0) {
            fprintf(stderr, "launch: unshare(CLONE_NEWUSER|CLONE_NEWPID): %s\n", strerror(errno));
            remove_session_dir(session_dir);
            free(input_sh);
            return 1;
        }
        char map_buf[64];
        (void)write_text_file("/proc/self/setgroups", "deny\n");
        snprintf(map_buf, sizeof(map_buf), "0 %u 1\n", (unsigned)uid);
        if (write_text_file("/proc/self/uid_map", map_buf) != 0) {
            fprintf(stderr, "launch: write uid_map: %s\n", strerror(errno));
            remove_session_dir(session_dir);
            free(input_sh);
            return 1;
        }
        snprintf(map_buf, sizeof(map_buf), "0 %u 1\n", (unsigned)gid);
        if (write_text_file("/proc/self/gid_map", map_buf) != 0) {
            fprintf(stderr, "launch: write gid_map: %s\n", strerror(errno));
            remove_session_dir(session_dir);
            free(input_sh);
            return 1;
        }
        userns_mode = true;
    } else {
        if (unshare(CLONE_NEWPID) != 0) {
            fprintf(stderr, "launch: unshare(CLONE_NEWPID): %s\n", strerror(errno));
            remove_session_dir(session_dir);
            free(input_sh);
            return 1;
        }
    }

    SignalMonitor signals = {.sfd = -1};
    if (signal_monitor_init(&signals) != 0) {
        fprintf(stderr, "launch: signalfd: %s\n", strerror(errno));
        remove_session_dir(session_dir);
        free(input_sh);
        return 1;
    }

    int liveness[2];
    if (pipe2(liveness, O_CLOEXEC) != 0) {
        fprintf(stderr, "launch: pipe2: %s\n", strerror(errno));
        signal_monitor_close(&signals);
        remove_session_dir(session_dir);
        free(input_sh);
        return 1;
    }

    RunConfig resolved = *cfg;
    resolved.dir = canon_dir;
    resolved.save = canon_save;

    pid_t ns_pid = fork();
    if (ns_pid < 0) {
        fprintf(stderr, "launch: fork PID 1: %s\n", strerror(errno));
        close(liveness[0]);
        close(liveness[1]);
        signal_monitor_close(&signals);
        remove_session_dir(session_dir);
        free(input_sh);
        return 1;
    }
    if (ns_pid == 0) {
        close(liveness[1]);
        SupervisorCtx ctx = {
            .cfg = &resolved,
            .staging_root = staging_root,
            .runtime_1 = canon_rt1,
            .runner_root = has_runner_root ? canon_runner_root : NULL,
            .runner_sqfs = has_runner_root ? NULL : runner_sqfs,
            .input_sh = input_sh,
            .userns_mode = userns_mode,
            .parent_liveness_fd = liveness[0],
            .signals = &signals,
        };
        int code = run_pid1_supervisor(&ctx);
        _exit(code);
    }

    close(liveness[0]);
    bool forwarded = false;
    int exit_code = 1;
    for (;;) {
        int status = 0;
        pid_t waited = waitpid(ns_pid, &status, WNOHANG);
        if (waited < 0) {
            if (errno == EINTR) continue;
            exit_code = 1;
            break;
        }
        if (waited == ns_pid) {
            exit_code = wait_status_to_code(status);
            break;
        }
        int sig = signal_monitor_wait(&signals, -1);
        if ((sig == SIGTERM || sig == SIGINT) && !forwarded) {
            forwarded = true;
            (void)kill(ns_pid, sig);
        }
    }

    close(liveness[1]);
    signal_monitor_close(&signals);
    remove_session_dir(session_dir);
    free(input_sh);
    return exit_code;
}

#endif
