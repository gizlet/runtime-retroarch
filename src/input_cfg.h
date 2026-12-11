#ifndef GIZLET_RETROARCH_INPUT_CFG_H
#define GIZLET_RETROARCH_INPUT_CFG_H

#include <stdbool.h>
#include <stddef.h>

/* Default Gizlet v1 input payload matching gizlet/os/launcher/src/input_resolve.rs. */
extern const char GIZLET_DEFAULT_INPUT_SH[];

/*
 * Resolves `gizlet input resolve --sh` from the host CLI (checking GIZLET_CLI,
 * /usr/bin/gizlet, then PATH). If no gizlet CLI is installed (and GIZLET_CLI is
 * unset), falls back to GIZLET_DEFAULT_INPUT_SH. If a CLI exists and fails,
 * returns -1 with an error message.
 *
 * Caller frees *out_buf.
 */
int resolve_gizlet_input_sh(char **out_buf, char *err, size_t err_cap);

/*
 * Parses `gizlet input resolve --sh` text and writes:
 *   <out_dir>/launch.cfg
 *   <out_dir>/autoconfig/r36s_Gamepad.cfg
 * Returns 0 on success, -1 on validation or I/O error (never leaves partial
 * launch.cfg on validation error).
 */
int write_retroarch_input_cfg(const char *sh_text, const char *out_dir,
                              const char *browse_dir, char *err, size_t err_cap);

#endif
