#include "midi.h"

uint8_t midi_msg_len(uint8_t status)
{
    if (status < 0x80u) {
        return 0;
    }
    if (status < 0xF0u) {
        switch (status & 0xF0u) {
        case MIDI_PROGRAM_CHANGE:
        case MIDI_CHANNEL_PRESSURE:
            return 2;
        default:
            return 3;
        }
    }
    switch (status) {
    case MIDI_MTC_QUARTER:
    case MIDI_SONG_SELECT:
        return 2;
    case MIDI_SONG_POSITION:
        return 3;
    case MIDI_TUNE_REQUEST:
        return 1;
    default:
        /* Real-time messages are single bytes (0xF9 / 0xFD are undefined but harmless). */
        return midi_is_realtime(status) ? 1 : 0;
    }
}

uint8_t midi_msg_serialize(const midi_msg_t *m, uint8_t *buf)
{
    uint8_t len = midi_msg_len(m->status);
    if (len >= 1) buf[0] = m->status;
    if (len >= 2) buf[1] = m->data1 & 0x7Fu;
    if (len >= 3) buf[2] = m->data2 & 0x7Fu;
    return len;
}
