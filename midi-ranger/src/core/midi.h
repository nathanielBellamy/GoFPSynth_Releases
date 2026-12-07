/*
 * midi.h - Core MIDI 1.0 definitions shared by every module.
 *
 * Portable: no hardware dependencies. Compiles for the STM32, plug-ins and the host.
 */
#ifndef MR_MIDI_H
#define MR_MIDI_H

#include <stdbool.h>
#include <stdint.h>

/* ---- Channel voice message types (upper nibble of status) -------------- */
#define MIDI_NOTE_OFF         0x80
#define MIDI_NOTE_ON          0x90
#define MIDI_POLY_PRESSURE    0xA0
#define MIDI_CONTROL_CHANGE   0xB0
#define MIDI_PROGRAM_CHANGE   0xC0
#define MIDI_CHANNEL_PRESSURE 0xD0
#define MIDI_PITCH_BEND       0xE0

/* ---- System common ----------------------------------------------------- */
#define MIDI_SYSEX_START      0xF0
#define MIDI_MTC_QUARTER      0xF1
#define MIDI_SONG_POSITION    0xF2
#define MIDI_SONG_SELECT      0xF3
#define MIDI_TUNE_REQUEST     0xF6
#define MIDI_SYSEX_END        0xF7

/* ---- System real-time (single byte, may appear anywhere) --------------- */
#define MIDI_CLOCK            0xF8
#define MIDI_START            0xFA
#define MIDI_CONTINUE         0xFB
#define MIDI_STOP             0xFC
#define MIDI_ACTIVE_SENSING   0xFE
#define MIDI_RESET            0xFF

/* ---- Useful controller numbers ----------------------------------------- */
#define MIDI_CC_SUSTAIN        64
#define MIDI_CC_ALL_SOUND_OFF 120
#define MIDI_CC_ALL_NOTES_OFF 123

#define MIDI_NOTE_COUNT 128

/* A complete, parsed MIDI message (anything except SysEx payload). */
typedef struct {
    uint8_t status; /* full status byte, e.g. 0x93 = note on, channel 4 */
    uint8_t data1;
    uint8_t data2;
} midi_msg_t;

static inline bool midi_is_status(uint8_t b) { return (b & 0x80u) != 0; }
static inline bool midi_is_realtime(uint8_t b) { return b >= 0xF8u; }
static inline bool midi_is_channel_msg(uint8_t status)
{
    return status >= 0x80u && status < 0xF0u;
}
static inline uint8_t midi_type(uint8_t status) { return status & 0xF0u; }
static inline uint8_t midi_channel(uint8_t status) { return status & 0x0Fu; }

/* Note-on with velocity 0 is, by spec, a note-off. */
static inline bool midi_is_note_on(const midi_msg_t *m)
{
    return midi_type(m->status) == MIDI_NOTE_ON && m->data2 != 0;
}
static inline bool midi_is_note_off(const midi_msg_t *m)
{
    return midi_type(m->status) == MIDI_NOTE_OFF ||
           (midi_type(m->status) == MIDI_NOTE_ON && m->data2 == 0);
}

static inline midi_msg_t midi_note_on(uint8_t ch, uint8_t note, uint8_t vel)
{
    midi_msg_t m = {(uint8_t)(MIDI_NOTE_ON | (ch & 0x0F)), note, vel};
    return m;
}
static inline midi_msg_t midi_note_off(uint8_t ch, uint8_t note, uint8_t vel)
{
    midi_msg_t m = {(uint8_t)(MIDI_NOTE_OFF | (ch & 0x0F)), note, vel};
    return m;
}

/*
 * Total length in bytes (status included) of a message with this status.
 * Returns 0 for SysEx and undefined statuses.
 */
uint8_t midi_msg_len(uint8_t status);

/*
 * Serialize a message into buf (at least 3 bytes). Returns byte count,
 * or 0 if the status byte is not serializable as a short message.
 */
uint8_t midi_msg_serialize(const midi_msg_t *m, uint8_t *buf);

#endif /* MR_MIDI_H */
