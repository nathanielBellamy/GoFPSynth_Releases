#include "midi_parser.h"

void midi_parser_init(midi_parser_t *p)
{
    p->running = 0;
    p->idx = 0;
    p->need = 0;
    p->in_sysex = false;
}

midi_parse_result_t midi_parser_feed(midi_parser_t *p, uint8_t byte, midi_msg_t *out)
{
    /* Real-time: emit immediately, touch no state (legal even inside SysEx). */
    if (midi_is_realtime(byte)) {
        out->status = byte;
        out->data1 = 0;
        out->data2 = 0;
        return MIDI_PARSE_MSG;
    }

    if (midi_is_status(byte)) {
        if (byte == MIDI_SYSEX_START) {
            p->in_sysex = true;
            p->running = 0;
            out->status = byte;
            return MIDI_PARSE_SYSEX;
        }
        if (byte == MIDI_SYSEX_END) {
            if (!p->in_sysex) {
                return MIDI_PARSE_NONE; /* stray EOX */
            }
            p->in_sysex = false;
            out->status = byte;
            return MIDI_PARSE_SYSEX;
        }

        /* Any other status byte terminates an unfinished SysEx. */
        p->in_sysex = false;
        p->idx = 0;

        uint8_t len = midi_msg_len(byte);
        if (len == 0) {
            p->running = 0; /* undefined status (F4/F5): drop, clear running status */
            return MIDI_PARSE_NONE;
        }
        if (len == 1) {
            p->running = 0; /* tune request: complete, clears running status */
            out->status = byte;
            out->data1 = 0;
            out->data2 = 0;
            return MIDI_PARSE_MSG;
        }
        p->running = byte;
        p->need = (uint8_t)(len - 1);
        return MIDI_PARSE_NONE;
    }

    /* Data byte. */
    if (p->in_sysex) {
        out->status = byte;
        return MIDI_PARSE_SYSEX;
    }
    if (p->running == 0) {
        return MIDI_PARSE_NONE; /* orphan data byte */
    }

    p->data[p->idx++] = byte;
    if (p->idx < p->need) {
        return MIDI_PARSE_NONE;
    }

    out->status = p->running;
    out->data1 = p->data[0];
    out->data2 = (p->need == 2) ? p->data[1] : 0;
    p->idx = 0;
    if (p->running >= 0xF0u) {
        p->running = 0; /* system common messages don't establish running status */
    }
    return MIDI_PARSE_MSG;
}
