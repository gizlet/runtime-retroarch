#include "cli.h"
#include "container.h"

#include <stdio.h>

#ifndef GIZLET_RUNNER_VERSION
#define GIZLET_RUNNER_VERSION "1.22.2"
#endif

int main(int argc, char **argv) {
    EnvConfig env = load_env_config(NULL, NULL);
    ParsedCommand cmd;
    char err[512];
    if (parse_cli_args(argc - 1, (const char *const *)(argv + 1), &env, &cmd, err, sizeof(err)) != 0) {
        fprintf(stderr, "launch: %s\n", err);
        print_usage();
        return 2;
    }

    switch (cmd.kind) {
        case CMD_HELP:
            print_usage();
            return 0;
        case CMD_VERSION:
            printf("io.gizlet.runtime-retroarch %s\n", GIZLET_RUNNER_VERSION);
            return 0;
        case CMD_RUN:
            return run_retroarch_container(&cmd.run);
    }
    return 1;
}
