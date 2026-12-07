/*
 * gf_preset.h - A family synth's whole setup as bytes: flash presets, SysEx, files.
 *
 * Like midi-ranger's settings (R4): "GF" + format version, then tagged records
 * { id (1 byte), length (2 bytes LE), data }. Unknown records are skipped; never reuse an id;
 * new fields go at the end of a record.
 *
 *   REC_ENGINE  the engine's name ("supersaw"): a preset for another engine is refused
 *   REC_NAME    the preset's name
 *   REC_VALUES  { table, id (LE16), normalized value (LE16, 0..65535) } for every setting that
 *               isn't at its default (readers set the defaults first). Normalized, so a
 *               parameter's range can change without breaking presets.
 *   REC_RANGER  midi-ranger's settings blob, exactly what settings_write() makes (the same
 *               bytes as its "Export for board": the synth wraps midi-ranger, plan answer 3)
 *   REC_EXTRA   the engine's own structured data, opaque here (Fuzz Buck: its key map)
 *
 * SysEx (plan answer 1: the same framing as midi-ranger, our own ids):
 *     F0 7D 'G' 'F' 03 <chunk> <count> <blob bytes, 7 in 8> F7
 * chunks of GF_PRESET_CHUNK blob bytes, applied when the last one arrives. A .syx file can
 * carry midi-ranger's pattern messages after them (its own F0 7D 'M' 'R' 02 ...).
 */
#ifndef GF_PRESET_H
#define GF_PRESET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "app.h" /* midi-ranger: app_config_t */
#include "gf_params.h"

#define GF_PRESET_VERSION 1
#define GF_PRESET_MAX 16384
#define GF_PRESET_TABLES 2 /* 0 = the engine's, 1 = the host's (gf_host_params) */
#define GF_PRESET_NAME_MAX 24

#define GF_PRESET_SYSEX_CHUNK 0x03
#define GF_PRESET_SYSEX_SLOT  0x04 /* F0 7D 'G' 'F' 04 <slot 0..15> F7: target scene slot on board */
#define GF_PRESET_CHUNK 512
#define GF_PRESET_CHUNKS ((GF_PRESET_MAX + GF_PRESET_CHUNK - 1) / GF_PRESET_CHUNK)
#define GF_PRESET_SYSEX_MSG_MAX (9 + (GF_PRESET_CHUNK * 8 + 6) / 7)
#define GF_PRESET_SYSEX_MAX (GF_PRESET_CHUNKS * GF_PRESET_SYSEX_MSG_MAX)

typedef struct {
    const char *engine;                              /* "supersaw" */
    const gf_param_table_t *table[GF_PRESET_TABLES]; /* NULL = none */
    void *ctx;
    /* write: current plain values; read: called for every instance (defaults first) */
    float (*get)(void *ctx, uint8_t table, uint16_t id);
    void (*set)(void *ctx, uint8_t table, uint16_t id, float plain);
    /* optional (NULL = none): the engine's own data. write returns 0 if `cap` is too small;
     * read is only called when the blob has a REC_EXTRA. */
    size_t (*extra_write)(void *ctx, uint8_t *buf, size_t cap);
    bool (*extra_read)(void *ctx, const uint8_t *buf, size_t len);
    /* optional (NULL = none): sequencer data (Formula Drum: gf_seq_write / gf_seq_read), REC_DATA. */
    size_t (*data_write)(void *ctx, uint8_t *buf, size_t cap);
    bool (*data_read)(void *ctx, const uint8_t *buf, size_t len);
} gf_preset_io_t;

/* Serialize. `ranger` may be NULL (no REC_RANGER). Returns the length, 0 if `cap` is short. */
size_t gf_preset_write(const gf_preset_io_t *io, const char *name, const app_config_t *ranger, uint8_t *buf,
                       size_t cap);

/*
 * Parse. Every setting of io's tables is set: its default, or the preset's value. If the blob
 * has a REC_RANGER and `ranger` isn't NULL, it is parsed into *ranger (fill it with defaults
 * first) and *has_ranger set. `name` (GF_PRESET_NAME_MAX) may be NULL. False if the blob isn't
 * ours, is corrupt or is for another engine: then nothing was set.
 */
bool gf_preset_read(const gf_preset_io_t *io, const uint8_t *buf, size_t len, char *name, app_config_t *ranger,
                    bool *has_ranger);

/* The SysEx messages carrying a blob (chunks). 0 if `cap` is too small. */
size_t gf_preset_to_sysex(const uint8_t *blob, size_t len, uint8_t *out, size_t cap);
/* Collect a complete chunk set from a .syx stream (other messages skipped) into `blob`.
 * Returns the blob length, 0 if there's no complete preset. */
size_t gf_preset_from_sysex(const uint8_t *msgs, size_t len, uint8_t *blob, size_t cap);

/* The same, a byte at a time (a board's MIDI IN): other messages are ignored. Returns the blob
 * length when a whole chunk set has arrived (then the blob is in `blob`), else 0. */
typedef struct {
    uint8_t msg[GF_PRESET_SYSEX_MSG_MAX];
    size_t n;      /* bytes of the message being received */
    bool ours;     /* it's F0 7D 'G' 'F' 03 so far */
    uint8_t got, expect;
} gf_preset_rx_t;
void gf_preset_rx_init(gf_preset_rx_t *rx);
size_t gf_preset_rx_byte(gf_preset_rx_t *rx, uint8_t byte, uint8_t *blob, size_t cap);

/* True if `msg` is F0 7D 'G' 'F' 04 <slot 0..15> F7 (target scene slot for board SysEx). */
bool gf_preset_sysex_slot(const uint8_t *msg, size_t len, uint8_t *slot);

#endif /* GF_PRESET_H */
