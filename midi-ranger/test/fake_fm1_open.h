/* fake_fm1_open.h - see fake_fm1_open.c. */
#ifndef MR_FAKE_FM1_OPEN_H
#define MR_FAKE_FM1_OPEN_H

#include "fm1.h"
#include "instrument.h"

#define FAKE_FM1_POSTS 4096

typedef struct {
    uint32_t now_ms;
    struct fm1_controls controls;
    uint64_t leds;
    uint16_t screen[240][240];
    unsigned blits;
    uint8_t post[FAKE_FM1_POSTS][3];
    int posts;
    uint8_t sent[FAKE_FM1_POSTS][3], sent_link[FAKE_FM1_POSTS];
    int sends;
    unsigned ready;
    /* instrument state */
    uint8_t volume[GROOVE_TRACKS], program[GROOVE_TRACKS], length[GROOVE_TRACKS];
    uint8_t midi_mode[GROOVE_TRACKS], type[GROOVE_TRACKS], mono[GROOVE_TRACKS], arp[GROOVE_TRACKS];
    uint8_t pan[GROOVE_TRACKS];
    uint8_t muted, solo, playing, clock_mode;
    uint16_t tempo;
    uint32_t revision, edit_rev, master_adc;
    int record_track;
    unsigned record_cursor;
    int cleared, loaded, saved, factory;
    unsigned flash_busy, flash_writes, flash_erases;
    uint8_t cur_slot;
    unsigned radio_flags, radio_role;
    uint8_t bt_audio;
    /* sound & drum sequencer state */
    uint8_t patch[GROOVE_TRACKS][156], adsr[GROOVE_TRACKS][4], adsr_on[GROOVE_TRACKS], op_mute[GROOVE_TRACKS];
    uint8_t tone[GROOVE_TRACKS][GROOVE_TONE_PARAMS];
    uint8_t drum_tone[GROOVE_DRUMS + 1][GROOVE_TONE_PARAMS];
    struct groove_step steps[GROOVE_TRACKS][GROOVE_STEPS];
    uint8_t step_prob[GROOVE_STEPS];
    uint8_t seq_settings[3];
    uint8_t lfo[GROOVE_TRACKS][4], fx_sends[GROOVE_TRACKS][2];
    uint8_t effects[4];
    int tone_part;
} fake_fm1_t;

extern fake_fm1_t fake_fm1;
extern uint8_t fake_fm1_flash[GROOVE_FLASH_BYTES];
void fake_fm1_reset(void);
void fake_fm1_reboot(void);

#endif
