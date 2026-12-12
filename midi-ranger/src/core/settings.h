/*
 * settings.h - One settings format for everything (refactor R4): flash presets
 * on the board, SysEx from an editor (or the VST3 plug-in), saved projects.
 *
 * Binary layout: "MR" + format version, then records { id, length, data }.
 * Records are written field by field (never memcpy of a struct), so the format
 * doesn't depend on how a compiler lays out app_config_t. Compatibility:
 *   - unknown record ids are skipped (older firmware, newer settings);
 *   - a record shorter than expected leaves its missing tail at the caller's
 *     defaults (newer firmware, older settings): new fields go at the END of a
 *     record, never in the middle.
 *
 * SysEx: F0 7D 'M' 'R' <cmd> <payload, 7 bits per byte> F7. 7D is MIDI's
 * "non-commercial" manufacturer id. The 8-bit blob is packed 7 bytes -> 8 (a byte of
 * high bits, then 7). Settings go in chunks (cmd SETTINGS_SYSEX_CHUNK): a full setup
 * is up to ~1.5 KB and the FM-1 takes at most 1 KB per SysEx message (plan/04).
 * The single-message cmd SETTINGS_SYSEX_SET (older senders) is still read.
 */
#ifndef MR_SETTINGS_H
#define MR_SETTINGS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "app.h"

#define SETTINGS_VERSION 1
#define SETTINGS_MAX_BYTES 2048 /* 16 parts (~900) + up to 128 destinations (~540) */

#define SETTINGS_SYSEX_ID   0x7D /* non-commercial / educational */
#define SETTINGS_SYSEX_SET  0x01 /* payload: a whole settings blob -> apply (read only) */
#define SETTINGS_SYSEX_CHUNK 0x03 /* <chunk> <count> <part of the blob>: apply after the last */
#define SETTINGS_CHUNK 512       /* blob bytes per message */
#define SETTINGS_CHUNKS ((SETTINGS_MAX_BYTES + SETTINGS_CHUNK - 1) / SETTINGS_CHUNK)
#define SETTINGS_SYSEX_MSG_MAX (9 + (SETTINGS_CHUNK * 8 + 6) / 7) /* one message: 595 */
#define SETTINGS_SYSEX_MAX (SETTINGS_CHUNKS * SETTINGS_SYSEX_MSG_MAX) /* all of them */

/* Serialize. Returns the length, or 0 if `cap` is too small. */
size_t settings_write(const app_config_t *cfg, uint8_t *buf, size_t cap);

/*
 * Parse into `cfg`, which the caller fills with defaults first (anything the
 * blob doesn't mention stays as it is). Returns false for a blob that isn't
 * ours or is corrupt; `cfg` may then be partly updated, so parse into a copy.
 */
bool settings_read(app_config_t *cfg, const uint8_t *buf, size_t len);

/* The SysEx messages (F0 ... F7, one after the other) carrying `cfg`: chunks of
 * SETTINGS_CHUNK blob bytes. 0 if `cap` is too small. */
size_t settings_to_sysex(const app_config_t *cfg, uint8_t *out, size_t cap);

/* SysEx messages one after the other (a .syx stream; other messages are skipped): if
 * they carry our settings (a complete chunk set, or one SETTINGS_SYSEX_SET), parse them
 * into `cfg` (defaults first, as for settings_read) and return true. */
bool settings_from_sysex(app_config_t *cfg, const uint8_t *msgs, size_t len);
/* One chunk message: its index, the count, and its blob bytes (at most SETTINGS_CHUNK). */
bool settings_chunk(const uint8_t *msg, size_t len, uint8_t *chunk, uint8_t *count, uint8_t *data, size_t *n);

#ifndef MR_NO_PART_PATTERNS
/*
 * One part's pattern (M13, R9: patterns travel apart from settings). "MP" + version,
 * then one record per non-empty step: { step index, length, fields... } with fields
 * written one by one, new ones at the end (a shorter record keeps the rest zero).
 * Empty patterns are 3 bytes. Write returns 0 if `cap` is too small.
 */
#define SETTINGS_PATTERN_MAX_BYTES (3 + 5 + CHORD_PAT_MAX_STEPS * (2 + 7 + CHORD_MAX_VOICES * 4))
size_t settings_write_pattern(const chord_pattern_t *pat, uint8_t *buf, size_t cap);
bool settings_read_pattern(chord_pattern_t *pat, const uint8_t *buf, size_t len);

/*
 * Patterns by SysEx (cmd SETTINGS_SYSEX_PATTERN): one pattern blob (above), split into
 * chunks so each message fits APP_SYSEX_IN_MAX:
 *     F0 7D 'M' 'R' 02 <port> <chunk> <count> <packed blob bytes> F7
 * `port` is the OUT port whose part owns the pattern (part n = port n); chunks go 0..count-1,
 * in order. The receiver (app.c) applies the pattern when the last chunk arrives; a chunk
 * out of order drops the transfer. Settings SysEx (01) never touches patterns (R9).
 */
#define SETTINGS_PATTERN_CHUNK 512 /* blob bytes per message */
#define SETTINGS_PATTERN_CHUNKS ((SETTINGS_PATTERN_MAX_BYTES + SETTINGS_PATTERN_CHUNK - 1) / SETTINGS_PATTERN_CHUNK)
#define SETTINGS_PATTERN_SYSEX_MAX (9 + (SETTINGS_PATTERN_CHUNK * 8 + 6) / 7)

/* Message `chunk` of `pat`'s transfer for `port`. Sets *count (the transfer's message
 * count) and returns the message length; 0 if `chunk` >= *count or `cap` is too small. */
size_t settings_pattern_to_sysex(const chord_pattern_t *pat, uint8_t port, uint8_t chunk, uint8_t *out,
                                 size_t cap, uint8_t *count);

/* Decode one pattern chunk message: its port, chunk index and count, and its blob bytes
 * (at most SETTINGS_PATTERN_CHUNK go to `data`). False if it isn't one of ours. */
bool settings_pattern_chunk(const uint8_t *msg, size_t len, uint8_t *port, uint8_t *chunk, uint8_t *count,
                            uint8_t *data, size_t *n);

/*
 * A whole setup as one SysEx stream (a .syx file): the settings message, then the
 * pattern messages of every port in `ports` (bit n = port n; empty patterns too, so the
 * receiver ends up with exactly these). `patterns` is indexed by port (CHORD_MAX_PARTS).
 * Returns the length; 0 if `cap` is too small.
 */
#define SETTINGS_DUMP_MAX (SETTINGS_SYSEX_MAX + CHORD_MAX_PARTS * SETTINGS_PATTERN_CHUNKS * SETTINGS_PATTERN_SYSEX_MAX)
size_t settings_dump_sysex(const app_config_t *cfg, const chord_pattern_t *patterns, app_mask_t ports, uint8_t *out,
                           size_t cap);
#endif /* MR_NO_PART_PATTERNS */
#define SETTINGS_SYSEX_PATTERN 0x02

#endif /* MR_SETTINGS_H */
