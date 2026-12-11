#ifndef GIZLET_RETROARCH_CLI_H
#define GIZLET_RETROARCH_CLI_H

#include <stdbool.h>
#include <stddef.h>

#define DEFAULT_RUNTIME_1 "/data/device/runtime/1"
#define LIBRETRO_CORE_DIR "/usr/lib/aarch64-linux-gnu/libretro"
#define MAX_PASS_ARGS 256

typedef enum {
    CMD_HELP = 0,
    CMD_VERSION,
    CMD_RUN,
} CommandKind;

typedef struct {
    const char *app_id;
    const char *app_dir;
    const char *save_dir;
    const char *runtime_1;
    const char *runner_root;
    const char *payload_root;
    const char *lang;
} EnvConfig;

typedef struct {
    const char *dir;
    const char *entry;
    const char *save;
    const char *core_arg;
    const char *core_so;
    const char *pass_args[MAX_PASS_ARGS];
    size_t pass_count;
    EnvConfig env;
} RunConfig;

typedef struct {
    CommandKind kind;
    RunConfig run;
} ParsedCommand;

/* Validates a canonical relative POSIX entry path inside --dir. */
bool validate_entry_relpath(const char *entry, char *err, size_t err_cap);

/* Resolves a core name (or file extension fallback) to a container .so path. */
const char *resolve_core_so(const char *core_name, const char *entry_relpath,
                            char *err, size_t err_cap);

/* Populates EnvConfig from getenv() (or a custom lookup function for testing). */
typedef const char *(*EnvLookupFn)(const char *key, void *ctx);
EnvConfig load_env_config(EnvLookupFn lookup, void *ctx);

/* Parses CLI argv[1..] into ParsedCommand. Returns 0 on success, non-zero on error. */
int parse_cli_args(int argc, const char *const *argv, const EnvConfig *env,
                   ParsedCommand *out, char *err, size_t err_cap);

void print_usage(void);

#endif
