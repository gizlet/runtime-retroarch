#define _POSIX_C_SOURCE 200809L

#include "cli.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *alias;
    const char *so_path;
} CoreMapping;

static const CoreMapping CORE_TABLE[] = {
    {"nestopia", LIBRETRO_CORE_DIR "/nestopia_libretro.so"},
    {"nestopia_libretro", LIBRETRO_CORE_DIR "/nestopia_libretro.so"},
    {"nestopia_libretro.so", LIBRETRO_CORE_DIR "/nestopia_libretro.so"},

    {"mgba", LIBRETRO_CORE_DIR "/mgba_libretro.so"},
    {"mgba_libretro", LIBRETRO_CORE_DIR "/mgba_libretro.so"},
    {"mgba_libretro.so", LIBRETRO_CORE_DIR "/mgba_libretro.so"},

    {"gambatte", LIBRETRO_CORE_DIR "/gambatte_libretro.so"},
    {"gambatte_libretro", LIBRETRO_CORE_DIR "/gambatte_libretro.so"},
    {"gambatte_libretro.so", LIBRETRO_CORE_DIR "/gambatte_libretro.so"},

    {"bsnes_mercury_performance", LIBRETRO_CORE_DIR "/bsnes_mercury_performance_libretro.so"},
    {"bsnes-mercury-performance", LIBRETRO_CORE_DIR "/bsnes_mercury_performance_libretro.so"},
    {"bsnes_mercury", LIBRETRO_CORE_DIR "/bsnes_mercury_performance_libretro.so"},
    {"bsnes-mercury", LIBRETRO_CORE_DIR "/bsnes_mercury_performance_libretro.so"},
    {"bsnes_mercury_performance_libretro", LIBRETRO_CORE_DIR "/bsnes_mercury_performance_libretro.so"},
    {"bsnes_mercury_performance_libretro.so", LIBRETRO_CORE_DIR "/bsnes_mercury_performance_libretro.so"},

    {"beetle_pce_fast", LIBRETRO_CORE_DIR "/mednafen_pce_fast_libretro.so"},
    {"beetle-pce-fast", LIBRETRO_CORE_DIR "/mednafen_pce_fast_libretro.so"},
    {"mednafen_pce_fast", LIBRETRO_CORE_DIR "/mednafen_pce_fast_libretro.so"},
    {"mednafen_pce_fast_libretro", LIBRETRO_CORE_DIR "/mednafen_pce_fast_libretro.so"},
    {"mednafen_pce_fast_libretro.so", LIBRETRO_CORE_DIR "/mednafen_pce_fast_libretro.so"},

    {"beetle_wswan", LIBRETRO_CORE_DIR "/mednafen_wswan_libretro.so"},
    {"beetle-wswan", LIBRETRO_CORE_DIR "/mednafen_wswan_libretro.so"},
    {"mednafen_wswan", LIBRETRO_CORE_DIR "/mednafen_wswan_libretro.so"},
    {"mednafen_wswan_libretro", LIBRETRO_CORE_DIR "/mednafen_wswan_libretro.so"},
    {"mednafen_wswan_libretro.so", LIBRETRO_CORE_DIR "/mednafen_wswan_libretro.so"},
};

typedef struct {
    const char *ext;
    const char *so_path;
} ExtMapping;

static const ExtMapping EXT_TABLE[] = {
    {".nes", LIBRETRO_CORE_DIR "/nestopia_libretro.so"},
    {".fds", LIBRETRO_CORE_DIR "/nestopia_libretro.so"},
    {".unf", LIBRETRO_CORE_DIR "/nestopia_libretro.so"},
    {".unif", LIBRETRO_CORE_DIR "/nestopia_libretro.so"},

    {".gba", LIBRETRO_CORE_DIR "/mgba_libretro.so"},

    {".gb", LIBRETRO_CORE_DIR "/gambatte_libretro.so"},
    {".gbc", LIBRETRO_CORE_DIR "/gambatte_libretro.so"},

    {".sfc", LIBRETRO_CORE_DIR "/bsnes_mercury_performance_libretro.so"},
    {".smc", LIBRETRO_CORE_DIR "/bsnes_mercury_performance_libretro.so"},

    {".pce", LIBRETRO_CORE_DIR "/mednafen_pce_fast_libretro.so"},

    {".ws", LIBRETRO_CORE_DIR "/mednafen_wswan_libretro.so"},
    {".wsc", LIBRETRO_CORE_DIR "/mednafen_wswan_libretro.so"},
};

static const char *non_empty(const char *s) {
    if (!s) return NULL;
    while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') s++;
    return *s ? s : NULL;
}

static bool ascii_ieq(const char *a, const char *b) {
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

bool validate_entry_relpath(const char *entry, char *err, size_t err_cap) {
    if (!entry || !entry[0]) {
        snprintf(err, err_cap, "--entry must not be empty");
        return false;
    }
    if (entry[0] == '/') {
        snprintf(err, err_cap, "--entry \"%s\" must be a relative POSIX path", entry);
        return false;
    }
    for (const char *p = entry; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '\\' || c == ':' || c < 0x20 || c == 0x7f) {
            snprintf(err, err_cap, "--entry \"%s\" contains disallowed characters", entry);
            return false;
        }
    }
    const char *seg = entry;
    while (true) {
        const char *slash = strchr(seg, '/');
        size_t len = slash ? (size_t)(slash - seg) : strlen(seg);
        if (len == 0 || (len == 1 && seg[0] == '.') ||
            (len == 2 && seg[0] == '.' && seg[1] == '.')) {
            snprintf(err, err_cap, "--entry \"%s\" must not contain empty, '.' or '..' segments", entry);
            return false;
        }
        if (!slash) break;
        seg = slash + 1;
    }
    return true;
}

const char *resolve_core_so(const char *core_name, const char *entry_relpath,
                            char *err, size_t err_cap) {
    if (core_name && core_name[0]) {
        for (size_t i = 0; i < sizeof(CORE_TABLE) / sizeof(CORE_TABLE[0]); i++) {
            if (strcmp(core_name, CORE_TABLE[i].alias) == 0) {
                return CORE_TABLE[i].so_path;
            }
        }
        snprintf(err, err_cap,
                 "unknown --core \"%s\"; expected one of: nestopia, mgba, gambatte, "
                 "bsnes_mercury_performance, beetle_pce_fast, beetle_wswan",
                 core_name);
        return NULL;
    }

    if (entry_relpath) {
        const char *dot = strrchr(entry_relpath, '.');
        if (dot) {
            for (size_t i = 0; i < sizeof(EXT_TABLE) / sizeof(EXT_TABLE[0]); i++) {
                if (ascii_ieq(dot, EXT_TABLE[i].ext)) {
                    return EXT_TABLE[i].so_path;
                }
            }
        }
    }

    snprintf(err, err_cap,
             "missing --core (and cannot infer core from entry \"%s\")",
             entry_relpath ? entry_relpath : "");
    return NULL;
}

static const char *default_getenv(const char *key, void *ctx) {
    (void)ctx;
    return getenv(key);
}

EnvConfig load_env_config(EnvLookupFn lookup, void *ctx) {
    if (!lookup) lookup = default_getenv;
    EnvConfig cfg;
    cfg.app_id = non_empty(lookup("GIZLET_APP_ID", ctx));
    cfg.app_dir = non_empty(lookup("GIZLET_APP_DIR", ctx));
    cfg.save_dir = non_empty(lookup("GIZLET_SAVE_DIR", ctx));
    cfg.runtime_1 = non_empty(lookup("GIZLET_RUNTIME_1", ctx));
    cfg.runner_root = non_empty(lookup("GIZLET_RUNNER_ROOT", ctx));
    if (!cfg.runner_root) {
        cfg.runner_root = non_empty(lookup("GIZLET_ROOTFS", ctx));
    }
    cfg.payload_root = non_empty(lookup("GIZLET_PAYLOAD_ROOT", ctx));
    cfg.lang = non_empty(lookup("GIZLET_LANG", ctx));
    return cfg;
}

static const char *strip_prefix(const char *arg, const char *prefix) {
    size_t n = strlen(prefix);
    return strncmp(arg, prefix, n) == 0 ? arg + n : NULL;
}

static int append_pass_arg(RunConfig *run, const char *arg, char *err, size_t err_cap) {
    if (run->pass_count >= MAX_PASS_ARGS) {
        snprintf(err, err_cap, "too many extra arguments after -- (max %d)", MAX_PASS_ARGS);
        return 2;
    }
    run->pass_args[run->pass_count++] = arg;
    return 0;
}

int parse_cli_args(int argc, const char *const *argv, const EnvConfig *env,
                   ParsedCommand *out, char *err, size_t err_cap) {
    memset(out, 0, sizeof(*out));
    out->run.env = *env;
    if (err_cap > 0) err[0] = '\0';

    if (argc < 1) {
        snprintf(err, err_cap, "missing subcommand; expected 'run'");
        return 2;
    }

    if (strcmp(argv[0], "--help") == 0 || strcmp(argv[0], "-h") == 0 || strcmp(argv[0], "help") == 0) {
        out->kind = CMD_HELP;
        return 0;
    }
    if (strcmp(argv[0], "--version") == 0 || strcmp(argv[0], "-V") == 0) {
        out->kind = CMD_VERSION;
        return 0;
    }
    if (strcmp(argv[0], "run") != 0) {
        snprintf(err, err_cap, "unknown subcommand \"%s\"; expected 'run'", argv[0]);
        return 2;
    }

    out->kind = CMD_RUN;
    const char *dir = NULL;
    const char *entry = NULL;
    const char *save = NULL;
    const char *core = NULL;

    int i = 1;
    while (i < argc) {
        const char *arg = argv[i];
        const char *val = NULL;

        if (strcmp(arg, "--") == 0) {
            i++;
            while (i < argc) {
                const char *p = argv[i];
                if ((val = strip_prefix(p, "--core=")) != NULL) {
                    core = val;
                } else if (strcmp(p, "--core") == 0) {
                    if (i + 1 >= argc) {
                        snprintf(err, err_cap, "--core requires a value");
                        return 2;
                    }
                    core = argv[++i];
                } else {
                    if (append_pass_arg(&out->run, p, err, err_cap) != 0) return 2;
                }
                i++;
            }
            break;
        }

        if (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0) {
            out->kind = CMD_HELP;
            return 0;
        }

        if ((val = strip_prefix(arg, "--dir=")) != NULL) {
            dir = val;
        } else if (strcmp(arg, "--dir") == 0) {
            if (i + 1 >= argc) {
                snprintf(err, err_cap, "--dir requires a value");
                return 2;
            }
            dir = argv[++i];
        } else if ((val = strip_prefix(arg, "--entry=")) != NULL) {
            entry = val;
        } else if (strcmp(arg, "--entry") == 0) {
            if (i + 1 >= argc) {
                snprintf(err, err_cap, "--entry requires a value");
                return 2;
            }
            entry = argv[++i];
        } else if ((val = strip_prefix(arg, "--save=")) != NULL) {
            save = val;
        } else if (strcmp(arg, "--save") == 0) {
            if (i + 1 >= argc) {
                snprintf(err, err_cap, "--save requires a value");
                return 2;
            }
            save = argv[++i];
        } else if ((val = strip_prefix(arg, "--core=")) != NULL) {
            core = val;
        } else if (strcmp(arg, "--core") == 0) {
            if (i + 1 >= argc) {
                snprintf(err, err_cap, "--core requires a value");
                return 2;
            }
            core = argv[++i];
        } else {
            snprintf(err, err_cap, "unexpected argument \"%s\"", arg);
            return 2;
        }
        i++;
    }

    if (!non_empty(dir)) {
        dir = env->payload_root ? env->payload_root : env->app_dir;
    }
    if (!non_empty(dir)) {
        snprintf(err, err_cap, "missing --dir (or GIZLET_PAYLOAD_ROOT / GIZLET_APP_DIR)");
        return 2;
    }
    if (!validate_entry_relpath(entry, err, err_cap)) {
        return 2;
    }
    if (!non_empty(save)) {
        save = env->save_dir;
    }
    if (!non_empty(save)) {
        snprintf(err, err_cap, "missing --save (or GIZLET_SAVE_DIR)");
        return 2;
    }

    const char *core_so = resolve_core_so(non_empty(core), entry, err, err_cap);
    if (!core_so) {
        return 2;
    }

    out->run.dir = dir;
    out->run.entry = entry;
    out->run.save = save;
    out->run.core_arg = non_empty(core);
    out->run.core_so = core_so;
    return 0;
}

void print_usage(void) {
    fputs("usage: launch run --dir=<dir> --entry=<relpath> --save=<save_dir> [-- [--core <core>] [retroarch args...]]\n"
          "       launch --version | --help\n",
          stderr);
}
