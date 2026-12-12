/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
 *
 * fm1_screen_shim.c - Thin non-LTO entry points for app/screen.c.
 *
 * FM1 Open's Build.ps1 compiles app/screen.c with -fno-lto -fno-inline-functions
 * (so the PI32 LTO plugin does not drop weak defaults). Keeping only these 5
 * forwarding wrappers in app/screen.c lets fm1_ui.c compile inside unity.inc
 * with full LTO, -Oz, inlining and string merging (flash budget).
 */
#include <stdint.h>
#include "instrument.h"

void mr_fm1_ui_init(void);
void mr_fm1_ui_control(void);
void mr_fm1_ui_tap(uint32_t now);
void mr_fm1_ui_mmc(unsigned command);
void mr_fm1_ui_snapshot(uint8_t state[8]);

void groove_screen_init(void) { mr_fm1_ui_init(); }
void groove_screen_control(void) { mr_fm1_ui_control(); }
void groove_screen_tap(uint32_t now) { mr_fm1_ui_tap(now); }
void groove_screen_mmc(unsigned command) { mr_fm1_ui_mmc(command); }
void groove_screen_snapshot(uint8_t state[8]) { mr_fm1_ui_snapshot(state); }
