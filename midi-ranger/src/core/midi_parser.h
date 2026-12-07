/*
 * midi_parser.h - Byte-stream MIDI 1.0 parser.
 *
 * Handles running status, real-time bytes interleaved anywhere (including
 * inside other messages and SysEx), and streams SysEx byte-by-byte so we
 * never need a SysEx buffer.
 */
#ifndef MR_MIDI_PARSER_H
#define MR_MIDI_PARSER_H

#include "midi.h"

typedef enum {
    MIDI_PARSE_NONE = 0, /* byte consumed, nothing complete yet          */
    MIDI_PARSE_MSG,      /* *out holds a complete short message          */
    MIDI_PARSE_SYSEX,    /* out->status holds one raw SysEx byte (F0..F7) */
} midi_parse_result_t;

typedef struct {
    uint8_t running; /* running status, 0 = none                   */
    uint8_t data[2];
    uint8_t idx;     /* data bytes collected so far                */
    uint8_t need;    /* data bytes needed for the running status   */
    bool in_sysex;
} midi_parser_t;

void midi_parser_init(midi_parser_t *p);
midi_parse_result_t midi_parser_feed(midi_parser_t *p, uint8_t byte, midi_msg_t *out);

#endif /* MR_MIDI_PARSER_H */
