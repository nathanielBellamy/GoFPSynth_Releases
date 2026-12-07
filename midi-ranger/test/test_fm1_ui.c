/*
 * Host tests for the 4-menu FM-1 UI (src/platform/fm1/ui/fm1_ui.c):
 *   - FX + GLO cycles Midi-Ranger -> Voice -> Drum -> Mix without misfires
 *   - Track layout invariant: Tracks 1..7 = Synth Voices, Track 8 = 808 Drum Machine
 *   - Midi-Ranger: Part enable/disable, engine & FM-1 preset selection, Dest routing,
 *     and isolated synth-part Edit-Solo (drums continue sounding)
 *   - Voice: raw 27-key audition, DX7 operator/mode/ADSR/LFO/FX editing, EDIT+black keys,
 *     and isolated synth-voice Edit-Solo (drums continue sounding)
 *   - Drum: 16-white-key step sequencer + live pad mode, per-drum lane clear,
 *     and isolated 808 drum Edit-Solo (synth voices continue sounding)
 *   - Mix: all 18 voices (Synth 1..7 + Drum 1..11), Mute/Solo keys + LEDs, Gain, CC 10 Pan,
 *     DX7 modulator brightness Cutoff, and Master FX
 *   - Button & key LED backlights across all menus
 */
#include <stdio.h>
#include <string.h>

#include "fake_fm1_open.h"
#include "midi_ranger/mr_fm1.h"
#include "midi_ranger/mr_fm1_glue.h"
#include "midi_ranger/params.h"
#include "test.h"

int g_test_failures;
int g_test_checks;

enum { OCT_DOWN, OCT_UP, FX, SCL, ENV, LFO, EDIT, GLO, HOME, SAVE, ARP, SEQ, PLAY, REC };
enum { M_RANGER, M_VOICE, M_DRUM, M_MIX };
enum { ENC_SELECT = 0, ENC_ALGO = 1, ENC_K1 = 2, ENC_K2 = 3, ENC_K3 = 4, ENC_K4 = 5, ENC_PRESETS = 6 };
#define KEY_C4 7

void mr_fm1_glue_test_reset(void);
const char *fm1_ui_row(unsigned row);
unsigned fm1_ui_menu(void);
unsigned fm1_ui_page(void);
void groove_screen_init(void);
void groove_screen_control(void);
void groove_screen_snapshot(uint8_t state[8]);

static const uint8_t white_keys[16] = {0, 2, 4, 6, 7, 9, 11, 12, 14, 16, 18, 19, 21, 23, 24, 26};
static const uint8_t edit_keys[10] = {1, 3, 5, 8, 10, 13, 15, 17, 20, 22};

static void run(unsigned ms)
{
    for (unsigned i = 0; i < ms; i++) {
        fake_fm1.now_ms++;
        mr_fm1_glue_poll();
        groove_screen_control();
    }
}

static void settle(void) { run(40); }

static void boot(void)
{
    fake_fm1_reset();
    mr_fm1_glue_test_reset();
    groove_screen_init();
    settle();
}

static void button(unsigned b, int down)
{
    if (down) fake_fm1.controls.buttons |= 1U << b;
    else fake_fm1.controls.buttons &= ~(1U << b);
    run(1);
}

static void tap(unsigned b) { button(b, 1); button(b, 0); }

static void press_fx_glo(void)
{
    /* Stagger FX and GLO by 15 ms like real human fingers to verify no misfire! */
    button(FX, 1);
    run(15);
    button(GLO, 1);
    run(5);
    button(FX, 0);
    run(5);
    button(GLO, 0);
    settle();
}

static void key(unsigned k, int down)
{
    if (down) fake_fm1.controls.keys |= 1U << k;
    else fake_fm1.controls.keys &= ~(1U << k);
    run(1);
}

static void turn(unsigned enc, int delta)
{
    fake_fm1.controls.encoders[enc] = (int16_t)delta;
    run(1);
}

static int led_on(unsigned l) { return (int)((fake_fm1.leds >> l) & 1ULL); }

static int note_ons(uint8_t ch, int note, int from)
{
    int n = 0;
    for (int i = from; i < fake_fm1.posts; i++)
        if (fake_fm1.post[i][0] == (0x90 | ch) && fake_fm1.post[i][2] && (note < 0 || fake_fm1.post[i][1] == note))
            n++;
    return n;
}

static int row_has(const char *text)
{
    for (unsigned r = 0; r < 15; r++) {
        char line[21];
        memcpy(line, fm1_ui_row(r), 20);
        line[20] = 0;
        if (strstr(line, text)) return 1;
    }
    return 0;
}

static void screenshot(const char *name)
{
    char path[512];
    snprintf(path, sizeof path, "%s/fm1-ui-%s.ppm", MR_TEST_OUT_DIR, name);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6\n240 240\n255\n");
    for (int y = 0; y < 240; y++)
        for (int x = 0; x < 240; x++) {
            uint16_t p = fake_fm1.screen[y][x];
            unsigned char rgb[3] = {(unsigned char)((p >> 11) << 3), (unsigned char)(((p >> 5) & 63) << 2),
                                    (unsigned char)((p & 31) << 3)};
            fwrite(rgb, 1, 3, f);
        }
    fclose(f);
}

/* ---- tests -------------------------------------------------------------------------- */

static void test_ui_boots_and_sanitizes_tracks(void)
{
    fake_fm1_reset();
    /* Simulate dirty flash where Track 5 was SAMPLER and Track 8 was PSG */
    fake_fm1.type[4] = GROOVE_SAMPLE;
    fake_fm1.type[7] = GROOVE_PSG;
    mr_fm1_glue_test_reset();
    groove_screen_init();
    settle();

    CHECK_EQ(fm1_ui_menu(), M_RANGER);
    CHECK(row_has("MR:PART"));
    CHECK_EQ(fake_fm1.type[4], GROOVE_DX7); /* sanitized to synth! */
    CHECK_EQ(fake_fm1.type[7], GROOVE_808); /* dedicated 808 drum machine! */
    CHECK(led_on(ARP));
    CHECK(led_on(HOME));
    screenshot("menu1-ranger-part");
}

static void test_ui_fx_glo_cycles_four_menus(void)
{
    boot();
    CHECK_EQ(fm1_ui_menu(), M_RANGER);

    press_fx_glo();
    CHECK_EQ(fm1_ui_menu(), M_VOICE);
    CHECK(row_has("VC:OVERVIEW"));
    CHECK_EQ(led_on(GLO), 0); /* GLO did NOT accidentally trigger Solo! */
    screenshot("menu2-voice");

    press_fx_glo();
    CHECK_EQ(fm1_ui_menu(), M_DRUM);
    CHECK(row_has("DR:SEQ"));
    CHECK(led_on(SEQ));
    screenshot("menu3-drum");

    press_fx_glo();
    CHECK_EQ(fm1_ui_menu(), M_MIX);
    CHECK(row_has("MIX"));
    CHECK(row_has("SYNTH 1-7"));
    screenshot("menu4-mix");

    press_fx_glo();
    CHECK_EQ(fm1_ui_menu(), M_RANGER);
    CHECK(row_has("MR:PART"));
}

static void test_ui_ranger_parts_presets_dest_and_solo(void)
{
    boot();
    /* Hold C4: conducts Parts 1..7 (Synth Voices 1..7), never Ch 10 drums */
    key(KEY_C4, 1);
    run(200);
    CHECK(led_on(14 + KEY_C4)); /* played key LED lights up! */
    CHECK_EQ(note_ons(0, 36, 0), 1);
    CHECK(note_ons(2, -1, 0) == 3);
    CHECK_EQ(note_ons(9, -1, 0), 0);
    key(KEY_C4, 0);
    run(20);

    /* Disable Part 1 with K1 left (or ARP tap), re-enable with K1 right */
    turn(ENC_K1, -1);
    settle();
    int at = fake_fm1.posts;
    key(KEY_C4, 1);
    run(50);
    CHECK_EQ(note_ons(0, -1, at), 0); /* Part 1 disabled! */
    CHECK_EQ(note_ons(2, -1, at), 3); /* Part 3 still plays! */
    key(KEY_C4, 0);
    turn(ENC_K1, 1); /* re-enable Part 1 */

    /* Select engine & preset for Part 1 from Midi-Ranger */
    turn(ENC_PRESETS, 5);
    CHECK_EQ(fake_fm1.program[0], 5);
    turn(ENC_K2, 1); /* DX7 -> 303 */
    CHECK_EQ(fake_fm1.type[0], GROOVE_303);
    turn(ENC_K2, -1); /* 303 -> DX7 */
    CHECK_EQ(fake_fm1.type[0], GROOVE_DX7);

    /* GLO tap = Edit-Solo on active Part (drums on Track 8 stay unmuted!) */
    tap(GLO);
    settle();
    CHECK(led_on(GLO));
    CHECK(row_has("SOLO"));
    CHECK_EQ((fake_fm1.muted >> 7) & 1U, 0);        /* Track 8 drums NOT muted */
    CHECK_EQ(fake_fm1.drum_tone[0][0], 70);         /* Kick level intact */

    at = fake_fm1.posts;
    key(KEY_C4, 1);
    run(50);
    CHECK_EQ(note_ons(0, -1, at), 1); /* Part 1 soloed -> sounds */
    CHECK_EQ(note_ons(2, -1, at), 0); /* Part 3 silenced by Part 1 solo */
    key(KEY_C4, 0);

    /* Turning SELECT moves Edit-Solo to Part 3! */
    turn(ENC_SELECT, 2);
    at = fake_fm1.posts;
    key(KEY_C4, 1);
    run(50);
    CHECK_EQ(note_ons(0, -1, at), 0);
    CHECK_EQ(note_ons(2, -1, at), 3);
    key(KEY_C4, 0);

    /* ALGO steps through 4-knob Midi-Ranger pages; FX tap opens DEST routing */
    turn(ENC_ALGO, 2);
    settle();
    CHECK(row_has("MR:VOICE 2"));
    turn(ENC_ALGO, 1);
    settle();
    CHECK(row_has("MR:RHYTHM"));
    CHECK(led_on(EDIT));
    screenshot("menu1-ranger-rhythm");

    tap(FX);
    settle();
    CHECK(row_has("MR:DEST"));
    CHECK(led_on(FX));
    turn(ENC_SELECT, 10); /* Part 8..16 reachable on DEST page for USB/BLE */
    CHECK_EQ(mr_fm1_glue()->edit_part, 12);

    /* Switching menu via FX+GLO auto-clears Edit-Solo! */
    press_fx_glo();
    CHECK_EQ(fm1_ui_menu(), M_VOICE);
    CHECK_EQ(led_on(GLO), 0);
    for (unsigned p = 0; p < 16; ++p)
        CHECK_EQ(mr_fm1_param_get(mr_fm1_glue(), (uint16_t)(PARAM_ID_PART_SOLO + p)), 0);
}

static void test_ui_voice_raw_audition_dx7_and_solo(void)
{
    boot();
    press_fx_glo(); /* M_VOICE */
    CHECK_EQ(fm1_ui_menu(), M_VOICE);

    /* Keys play selected Synth Voice raw (not Midi-Ranger chord ensemble!) */
    turn(ENC_SELECT, 2); /* Synth Voice 3 (ch 2) */
    int at = fake_fm1.posts;
    key(KEY_C4, 1);
    run(50);
    CHECK(led_on(14 + KEY_C4));
    CHECK_EQ(note_ons(2, 60, at), 1); /* single raw note on Voice 3 */
    CHECK_EQ(note_ons(0, -1, at), 0); /* Bass 1 did NOT trigger */
    key(KEY_C4, 0);

    /* GLO tap solos Voice 3 among Synth Voices 1..7, leaving Track 8 drums audible! */
    tap(GLO);
    settle();
    CHECK(led_on(GLO));
    CHECK_EQ(fake_fm1.muted, 0x7BU); /* Voices 1,2,4,5,6,7 muted (0b01111011); Voice 3 & Track 8 unmuted! */
    CHECK_EQ(fake_fm1.drum_tone[0][0], 70);

    /* Turning SELECT to Voice 4 moves Solo to Voice 4 */
    turn(ENC_SELECT, 1);
    CHECK_EQ(fake_fm1.muted, 0x77U); /* Voice 4 & Track 8 unmuted */
    tap(GLO); /* Solo off */
    CHECK_EQ(fake_fm1.muted, 0U);

    /* Shortcut buttons & LEDs: EDIT, SCL, ENV, LFO, FX */
    tap(EDIT);
    settle();
    CHECK(row_has("VC:OP TUNE"));
    CHECK(led_on(EDIT));

    /* EDIT + black key 2 selects OP 3; holding it 500 ms mutes OP 3 */
    button(EDIT, 1);
    key(edit_keys[2], 1);
    run(520);
    CHECK_EQ(fake_fm1.op_mute[3], 1U << 2);
    key(edit_keys[2], 0);
    key(edit_keys[8], 1); /* MONO black key */
    key(edit_keys[8], 0);
    CHECK_EQ(fake_fm1.mono[3], 1U);
    button(EDIT, 0);

    tap(SCL);
    settle();
    CHECK(row_has("VC:OP SCALE"));
    CHECK(led_on(SCL));

    tap(ENV);
    settle();
    CHECK(row_has("VC:ADSR ENV"));
    CHECK(led_on(ENV));
    turn(ENC_K1, 25);
    CHECK_EQ(fake_fm1.adsr[3][0], 25);

    tap(LFO);
    settle();
    CHECK(row_has("VC:DX7 LFO"));
    CHECK(led_on(LFO));

    tap(FX);
    settle();
    CHECK(row_has("VC:VOICE FX"));
    CHECK(led_on(FX));
    screenshot("menu2-voice-fx");
}

static void test_ui_drum_sequencer_pads_and_solo(void)
{
    boot();
    press_fx_glo(); /* M_VOICE */
    press_fx_glo(); /* M_DRUM */
    CHECK_EQ(fm1_ui_menu(), M_DRUM);
    CHECK(led_on(SEQ));

    /* BD starts with 0x1111 (steps 1, 5, 9, 13 lit on white keys) */
    CHECK(led_on(14 + white_keys[0]));
    CHECK(!led_on(14 + white_keys[1]));

    /* Press white key 2 -> toggles step 2 ON for BD */
    key(white_keys[1], 1);
    key(white_keys[1], 0);
    settle();
    CHECK((groove_drum_steps(7, 0) >> 1) & 1U);
    CHECK(led_on(14 + white_keys[1]));

    /* GLO tap in Drum menu solos BD among the 11 drums; Synth Voices 1..7 remain unmuted! */
    tap(GLO);
    settle();
    CHECK(led_on(GLO));
    CHECK_EQ(fake_fm1.muted, 0U); /* all synth voices still audible! */
    CHECK_EQ(fake_fm1.drum_tone[0][0], 70); /* BD audible */
    CHECK_EQ(fake_fm1.drum_tone[1][0], 0);  /* SD silenced */
    CHECK_EQ(fake_fm1.drum_tone[6][0], 0);  /* CP silenced */

    /* Turn SELECT to Snare (drum 1) -> solo follows to Snare! */
    turn(ENC_SELECT, 1);
    settle();
    CHECK_EQ(fake_fm1.drum_tone[0][0], 0);
    CHECK_EQ(fake_fm1.drum_tone[1][0], 70);

    tap(GLO); /* unsolo -> all 11 drum levels restored! */
    CHECK_EQ(fake_fm1.drum_tone[0][0], 70);
    CHECK_EQ(fake_fm1.drum_tone[6][0], 70);

    /* Tap SEQ -> Live Pad Mode: pressing key 6 triggers Clap (note 39) on Ch 10 & selects Clap! */
    tap(SEQ);
    settle();
    CHECK_EQ(led_on(SEQ), 0);
    int at = fake_fm1.posts;
    key(6, 1);
    run(10);
    CHECK_EQ(note_ons(9, 39, at), 1);
    CHECK(row_has("CLAP"));
    key(6, 0);

    /* EDIT + REC clears only the selected drum lane (Clap) first, leaving Kick intact! */
    CHECK(groove_drum_steps(7, 6) != 0);
    button(EDIT, 1);
    tap(REC);
    button(EDIT, 0);
    settle();
    CHECK_EQ(groove_drum_steps(7, 6), 0ULL);
    CHECK(groove_drum_steps(7, 0) != 0ULL); /* Kick still intact! */
}

static void test_ui_mix_18_voices_pan_cutoff_and_master_fx(void)
{
    boot();
    press_fx_glo();
    press_fx_glo();
    press_fx_glo(); /* M_MIX */
    CHECK_EQ(fm1_ui_menu(), M_MIX);

    /* Channel 0 = V1 (DX7, Alg 1: OP1,3 carriers, OP2,4,5,6 modulators at base 80) */
    turn(ENC_K1, 10);  /* Gain: 90 -> 100 */
    CHECK_EQ(fake_fm1.volume[0], 100);
    turn(ENC_K2, -20); /* Pan: 64 -> 44 (L20 via CC 10) */
    CHECK_EQ(fake_fm1.pan[0], 44);
    turn(ENC_K3, -32); /* DX7 Cutoff: 64 -> 32 (halves modulator levels 80 -> 40, keeps carriers at 80!) */
    CHECK_EQ(fake_fm1.patch[0][(5 - 0) * 21 + 16], 80); /* OP1 carrier untouched */
    CHECK_EQ(fake_fm1.patch[0][(5 - 1) * 21 + 16], 40); /* OP2 modulator scaled to 40! */
    CHECK_EQ(fake_fm1.patch[0][(5 - 2) * 21 + 16], 80); /* OP3 carrier untouched */
    CHECK_EQ(fake_fm1.patch[0][(5 - 3) * 21 + 16], 40); /* OP4 modulator scaled to 40! */

    /* White keys 1..7 Mute and 9..15 Solo Synth Voices, lighting LEDs! */
    key(white_keys[1], 1);
    key(white_keys[1], 0); /* Mute V2 */
    settle();
    CHECK((fake_fm1.muted >> 1) & 1U);
    CHECK(led_on(14 + white_keys[1]));

    key(white_keys[8], 1);
    key(white_keys[8], 0); /* Solo V1 (also silences drums on full Mix!) */
    settle();
    CHECK(led_on(14 + white_keys[8]));
    CHECK(led_on(GLO));
    CHECK_EQ(fake_fm1.drum_tone[0][0], 0); /* Mix solo silences non-soloed drums too */

    /* HOME clears all mutes & solos, second HOME restores them! */
    tap(HOME);
    settle();
    CHECK_EQ(fake_fm1.muted, 0U);
    CHECK_EQ(fake_fm1.drum_tone[0][0], 70);
    tap(HOME);
    settle();
    CHECK_EQ(fake_fm1.drum_tone[0][0], 0);
    tap(HOME); /* leave clean */

    /* Scroll into Drum channels (ch 7 = BD) and edit individual drum Gain, Pan, Cutoff (Tone) */
    turn(ENC_PRESETS, 1); /* Jump to Drums 1-8 bank */
    settle();
    CHECK(row_has("DRUMS 1-8"));
    screenshot("menu4-mix-drums");
    turn(ENC_K1, 15); /* BD Gain: 70 -> 85 */
    turn(ENC_K2, 12); /* BD Pan: 64 -> 76 (R12) */
    turn(ENC_K3, -10); /* BD Tone/Cutoff: 64 -> 54 */
    CHECK_EQ(fake_fm1.drum_tone[0][0], 85);
    CHECK_EQ(fake_fm1.drum_tone[0][7], 76);
    CHECK_EQ(fake_fm1.drum_tone[0][1], 54);

    /* FX tap opens Master FX */
    tap(FX);
    settle();
    CHECK(row_has("MIX:FX"));
    CHECK(led_on(FX));
    turn(ENC_K1, 10); /* RevTime: 70 -> 80 */
    CHECK_EQ(fake_fm1.effects[0], 80);
    screenshot("menu4-mix-fx");
}

static void test_ui_project_ble_and_slim_build(void)
{
    boot();
    tap(SAVE);
    settle();
    CHECK(row_has("PROJECT"));
    CHECK(led_on(SAVE));
    turn(ENC_K1, 1); /* SAVE mode */
    tap(SAVE);
    CHECK_EQ(fake_fm1.saved, 1);

    button(HOME, 1);
    tap(GLO);
    button(HOME, 0);
    settle();
    CHECK(row_has("BLUETOOTH"));
    screenshot("modal-ble");
    tap(HOME);
    settle();
    CHECK_EQ(fm1_ui_menu(), M_RANGER);

    /* Verify slim FM-1 compile flags */
    CHECK(param_at(0)->name == NULL);
    CHECK(param_by_key("panic") == NULL);
    CHECK(param_by_key("rec") == NULL);
}

static void press_oct_combo(void)
{
    /* Stagger OCT_DOWN and OCT_UP by 15 ms like real fingers: toggles HOLD without shifting octave */
    button(OCT_DOWN, 1);
    run(15);
    button(OCT_UP, 1);
    run(5);
    button(OCT_DOWN, 0);
    run(5);
    button(OCT_UP, 0);
    settle();
}

static void test_ui_oct_combo_toggles_hold(void)
{
    boot();
    mr_fm1_t *mr = mr_fm1_glue();
    CHECK_EQ(mr_fm1_param_get(mr, PARAM_ID_LATCH), 0);
    CHECK(!led_on(OCT_DOWN) && !led_on(OCT_UP));

    /* Single octave tap shifts octave and lights its LED */
    tap(OCT_UP);
    settle();
    CHECK(led_on(OCT_UP) && !led_on(OCT_DOWN));
    CHECK_EQ(mr_fm1_param_get(mr, PARAM_ID_LATCH), 0);
    tap(OCT_DOWN);
    settle();
    CHECK(!led_on(OCT_UP) && !led_on(OCT_DOWN));

    /* Pressing both octave buttons toggles HOLD on without shifting octave */
    press_oct_combo();
    CHECK_EQ(mr_fm1_param_get(mr, PARAM_ID_LATCH), 1);
    CHECK(led_on(OCT_DOWN) && led_on(OCT_UP));
    CHECK(row_has("HOLD"));

    /* Playing and releasing a key keeps midi-ranger holding/arpeggiating it */
    int before = fake_fm1.posts;
    key(KEY_C4, 1);
    run(40);
    key(KEY_C4, 0);
    run(300);
    CHECK(note_ons(0, -1, before) > 0);
    CHECK(app_harmony(&mr->app)->count > 0);

    /* Pressing both octave buttons again toggles HOLD off and releases the chord */
    press_oct_combo();
    CHECK_EQ(mr_fm1_param_get(mr, PARAM_ID_LATCH), 0);
    CHECK(!led_on(OCT_DOWN) && !led_on(OCT_UP)); /* octave stayed at 0 (no misfire) */
    CHECK_EQ(app_harmony(&mr->app)->count, 0);
}

int main(void)
{
    printf("midi-ranger FM-1 4-menu UI tests\n");
    RUN_TEST(test_ui_boots_and_sanitizes_tracks);
    RUN_TEST(test_ui_fx_glo_cycles_four_menus);
    RUN_TEST(test_ui_ranger_parts_presets_dest_and_solo);
    RUN_TEST(test_ui_voice_raw_audition_dx7_and_solo);
    RUN_TEST(test_ui_drum_sequencer_pads_and_solo);
    RUN_TEST(test_ui_mix_18_voices_pan_cutoff_and_master_fx);
    RUN_TEST(test_ui_project_ble_and_slim_build);
    RUN_TEST(test_ui_oct_combo_toggles_hold);
    printf("\n%d checks, %d failures\n", g_test_checks, g_test_failures);
    return g_test_failures ? 1 : 0;
}
