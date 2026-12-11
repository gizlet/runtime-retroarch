#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE 1
#endif

#include "cli.h"
#include "input_cfg.h"

#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct {
    const char *key;
    const char *val;
} MockEnvItem;

typedef struct {
    const MockEnvItem *items;
    size_t count;
} MockEnv;

static const char *mock_lookup(const char *key, void *ctx) {
    const MockEnv *env = (const MockEnv *)ctx;
    for (size_t i = 0; i < env->count; i++) {
        if (strcmp(env->items[i].key, key) == 0) return env->items[i].val;
    }
    return NULL;
}

static char *read_entire_file(const char *path) {
    FILE *f = fopen(path, "r");
    assert(f != NULL);
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    assert(sz >= 0);
    fseek(f, 0, SEEK_SET);
    char *buf = malloc((size_t)sz + 1);
    assert(buf != NULL);
    size_t n = fread(buf, 1, (size_t)sz, f);
    buf[n] = '\0';
    fclose(f);
    return buf;
}

static void assert_line(const char *path, const char *expected) {
    char *content = read_entire_file(path);
    size_t elen = strlen(expected);
    const char *p = content;
    bool found = false;
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        if (len == elen && strncmp(p, expected, elen) == 0) {
            found = true;
            break;
        }
        if (!nl) break;
        p = nl + 1;
    }
    if (!found) {
        fprintf(stderr, "Missing expected line in %s: %s\n--- actual ---\n%s\n", path, expected, content);
        abort();
    }
    free(content);
}

static void assert_absent_prefix(const char *path, const char *prefix) {
    char *content = read_entire_file(path);
    size_t plen = strlen(prefix);
    const char *p = content;
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        if (len >= plen && strncmp(p, prefix, plen) == 0) {
            fprintf(stderr, "Unexpected prefix in %s: %s\n--- actual ---\n%s\n", path, prefix, content);
            abort();
        }
        if (!nl) break;
        p = nl + 1;
    }
    free(content);
}

static void test_cli_and_core_mapping(void) {
    MockEnvItem items[] = {
        {"GIZLET_RUNTIME_1", "/data/device/runtime/1"},
    };
    MockEnv m = {items, 1};
    EnvConfig env = load_env_config(mock_lookup, &m);
    ParsedCommand cmd;
    char err[256];

    const char *argv1[] = {
        "run", "--dir=/data/apps/nes_game", "--entry=roms/mario.nes",
        "--save=/data/saves/nes_game", "--", "--core", "nestopia", "--max-frames=120"
    };
    assert(parse_cli_args(8, argv1, &env, &cmd, err, sizeof(err)) == 0);
    assert(cmd.kind == CMD_RUN);
    assert(strcmp(cmd.run.dir, "/data/apps/nes_game") == 0);
    assert(strcmp(cmd.run.entry, "roms/mario.nes") == 0);
    assert(strcmp(cmd.run.save, "/data/saves/nes_game") == 0);
    assert(strcmp(cmd.run.core_so, "/usr/lib/aarch64-linux-gnu/libretro/nestopia_libretro.so") == 0);
    assert(cmd.run.pass_count == 1);
    assert(strcmp(cmd.run.pass_args[0], "--max-frames=120") == 0);

    const char *cores[][2] = {
        {"nestopia", "/usr/lib/aarch64-linux-gnu/libretro/nestopia_libretro.so"},
        {"mgba", "/usr/lib/aarch64-linux-gnu/libretro/mgba_libretro.so"},
        {"gambatte", "/usr/lib/aarch64-linux-gnu/libretro/gambatte_libretro.so"},
        {"bsnes_mercury_performance", "/usr/lib/aarch64-linux-gnu/libretro/bsnes_mercury_performance_libretro.so"},
        {"beetle_pce_fast", "/usr/lib/aarch64-linux-gnu/libretro/mednafen_pce_fast_libretro.so"},
        {"mednafen_pce_fast", "/usr/lib/aarch64-linux-gnu/libretro/mednafen_pce_fast_libretro.so"},
        {"beetle_wswan", "/usr/lib/aarch64-linux-gnu/libretro/mednafen_wswan_libretro.so"},
        {"mednafen_wswan", "/usr/lib/aarch64-linux-gnu/libretro/mednafen_wswan_libretro.so"},
    };
    for (size_t i = 0; i < sizeof(cores) / sizeof(cores[0]); i++) {
        const char *so = resolve_core_so(cores[i][0], "rom.bin", err, sizeof(err));
        assert(so != NULL && strcmp(so, cores[i][1]) == 0);
    }
    assert(resolve_core_so("../../evil.so", "rom.nes", err, sizeof(err)) == NULL);

    /* Env fallbacks for GIZLET_PAYLOAD_ROOT and GIZLET_SAVE_DIR. */
    MockEnvItem fb_items[] = {
        {"GIZLET_PAYLOAD_ROOT", "/run/payload"},
        {"GIZLET_SAVE_DIR", "/data/saves/gba"},
    };
    MockEnv fb = {fb_items, 2};
    EnvConfig fb_env = load_env_config(mock_lookup, &fb);
    const char *argv_fb[] = {"run", "--entry", "game.gba"};
    assert(parse_cli_args(3, argv_fb, &fb_env, &cmd, err, sizeof(err)) == 0);
    assert(strcmp(cmd.run.dir, "/run/payload") == 0);
    assert(strcmp(cmd.run.save, "/data/saves/gba") == 0);
    assert(strcmp(cmd.run.core_so, "/usr/lib/aarch64-linux-gnu/libretro/mgba_libretro.so") == 0);

    /* Reject unsafe entry paths and missing args. */
    const char *bad_entries[] = {"", "/abs/rom.nes", "../escape.nes", "a/../b.nes", "./rom.nes", "a//b.nes", "a\\b.nes", "C:rom.nes"};
    for (size_t i = 0; i < sizeof(bad_entries) / sizeof(bad_entries[0]); i++) {
        assert(!validate_entry_relpath(bad_entries[i], err, sizeof(err)));
    }
    const char *bad_unknown[] = {"run", "--dir=/x", "--entry=a.nes", "--save=/s", "--bogus"};
    assert(parse_cli_args(5, bad_unknown, &env, &cmd, err, sizeof(err)) != 0);
}

static void fmt_check(char *dst, size_t cap, const char *a, const char *b) {
    int n = snprintf(dst, cap, "%s%s", a, b);
    assert(n >= 0 && (size_t)n < cap);
}

static void test_input_cfg(void) {
    char tmp_tmpl[] = "/tmp/ra-input-test.XXXXXX";
    char *work = mkdtemp(tmp_tmpl);
    assert(work != NULL);

    char out1[256], out2[256], out3[256], err[256];
    fmt_check(out1, sizeof(out1), work, "/default");
    assert(write_retroarch_input_cfg(GIZLET_DEFAULT_INPUT_SH, out1, "/run/content", err, sizeof(err)) == 0);
    char l1[512], a1[512];
    fmt_check(l1, sizeof(l1), out1, "/launch.cfg");
    fmt_check(a1, sizeof(a1), out1, "/autoconfig/r36s_Gamepad.cfg");
    assert_line(l1, "rgui_browser_directory = \"/run/content\"");
    assert_line(l1, "menu_swap_ok_cancel_buttons = \"false\"");
    assert_line(l1, "input_analog_deadzone = \"0.2\"");
    assert_line(l1, "input_player1_a = \"space\"");
    assert_line(l1, "input_player1_b = \"backspace\"");
    assert_line(l1, "input_enable_hotkey = \"o\"");
    assert_line(l1, "input_menu_toggle = \"i\"");
    assert_line(l1, "input_load_state = \"q\"");
    assert_line(l1, "input_save_state = \"e\"");
    assert_line(l1, "input_toggle_fast_forward = \"c\"");
    assert_line(a1, "input_b_btn = \"0\"");
    assert_line(a1, "input_a_btn = \"1\"");
    assert_line(a1, "input_enable_hotkey_btn = \"8\"");

    /* Swapped A/B flips menu_swap_ok_cancel_buttons without double-swapping autoconfig. */
    const char *swapped_sh =
        "GIZLET_INPUT_VERSION=1\n"
        "GIZLET_SWAP_AB_RESOLVED=1\n"
        "GIZLET_GAMEPAD_A=south\n"
        "GIZLET_GAMEPAD_B=east\n"
        "GIZLET_GAMEPAD_X=north\n"
        "GIZLET_GAMEPAD_Y=west\n"
        "GIZLET_GAMEPAD_SELECT=back\n"
        "GIZLET_GAMEPAD_L1=left_shoulder\n"
        "GIZLET_GAMEPAD_R1=right_shoulder\n"
        "GIZLET_GAMEPAD_R2=right_trigger\n"
        "GIZLET_KEYBOARD_A=Space\n"
        "GIZLET_KEYBOARD_B=Backspace\n"
        "GIZLET_KEYBOARD_SELECT=KeyO\n"
        "GIZLET_DEADZONE_LEFT=0.25\n"
        "GIZLET_DEADZONE_RIGHT=0.18\n";
    fmt_check(out2, sizeof(out2), work, "/swapped");
    assert(write_retroarch_input_cfg(swapped_sh, out2, "/run/content", err, sizeof(err)) == 0);
    char l2[512], a2[512];
    fmt_check(l2, sizeof(l2), out2, "/launch.cfg");
    fmt_check(a2, sizeof(a2), out2, "/autoconfig/r36s_Gamepad.cfg");
    assert_line(l2, "menu_swap_ok_cancel_buttons = \"true\"");
    assert_line(a2, "input_b_btn = \"0\"");
    assert_line(a2, "input_a_btn = \"1\"");

    /* Unbound select disables hotkeys. */
    const char *no_select_sh =
        "GIZLET_INPUT_VERSION=1\n"
        "GIZLET_SWAP_AB_RESOLVED=0\n"
        "GIZLET_DEADZONE_LEFT=0.2\n"
        "GIZLET_DEADZONE_RIGHT=0.18\n";
    fmt_check(out3, sizeof(out3), work, "/noselect");
    assert(write_retroarch_input_cfg(no_select_sh, out3, "/run/content", err, sizeof(err)) == 0);
    char l3[512], a3[512];
    fmt_check(l3, sizeof(l3), out3, "/launch.cfg");
    fmt_check(a3, sizeof(a3), out3, "/autoconfig/r36s_Gamepad.cfg");
    assert_line(l3, "input_enable_hotkey = \"nul\"");
    assert_line(l3, "input_menu_toggle = \"nul\"");
    assert_absent_prefix(a3, "input_enable_hotkey_btn");

    /* Validation errors must reject cleanly. */
    assert(write_retroarch_input_cfg("GIZLET_INPUT_VERSION=2\n", out3, "/run/content", err, sizeof(err)) != 0);
    assert(write_retroarch_input_cfg("GIZLET_INPUT_VERSION=1\nGIZLET_SWAP_AB_RESOLVED=0\nGIZLET_DEADZONE_LEFT=1.5\nGIZLET_DEADZONE_RIGHT=0.2\n", out3, "/run/content", err, sizeof(err)) != 0);
    assert(write_retroarch_input_cfg(GIZLET_DEFAULT_INPUT_SH, out3, "/bad\"dir", err, sizeof(err)) != 0);

    char rm_cmd[600];
    assert(snprintf(rm_cmd, sizeof(rm_cmd), "rm -rf '%s'", work) < (int)sizeof(rm_cmd));
    int rc = system(rm_cmd);
    assert(rc == 0);
}

int main(void) {
    test_cli_and_core_mapping();
    test_input_cfg();
    puts("test_runner: all unit tests passed");
    return 0;
}
