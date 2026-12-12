/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
 *
 * mr_fm1_glue.h - midi-ranger hooks called from FM1 Open (see fm1_open.patch).
 * Each hook returns nonzero when midi-ranger took the message: the caller then
 * skips its own handling.
 */
#ifndef MR_FM1_GLUE_H
#define MR_FM1_GLUE_H

#include <stddef.h>
#include <stdint.h>

#include "fm1.h"

/* MIDI routing task: fm1_app_midi_received (DIN/TRS, USB, BLE). */
int mr_fm1_glue_midi_in(unsigned source, const uint8_t *message, size_t bytes);
/* Control task: groove_midi_local (the FM-1's own keys). */
int mr_fm1_glue_local(const uint8_t *message, size_t bytes);
/* fm1_app_sysex: settings / patterns from the plug-in's "Export for board...". */
int mr_fm1_glue_sysex(const uint8_t *message, size_t bytes);
/* Control task, every iteration: groove_midi_poll. */
void mr_fm1_glue_poll(void);

/* FM1 Open's original groove_midi_local (renamed by the patch): posts to the
 * FM-1's tracks and mirrors to MIDI out per its LIVE OUT setting. */
int groove_midi_local_direct(const uint8_t *message, size_t bytes);

/* Live persistence & state export (control task, implemented in fm1_ui.c). */
int mr_fm1_persist_boot_proj(void);
unsigned mr_fm1_ui_export_size(void);
int mr_fm1_ui_export_state(uint8_t *dst, unsigned cap);

#ifdef MR_FM1_H
mr_fm1_t *mr_fm1_glue(void); /* the instance (started on first use) */
#endif

#ifdef FM1_HOST_TEST
void mr_fm1_glue_test_reset(void);
#endif

#endif
