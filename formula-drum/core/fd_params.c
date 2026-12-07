/*
 * fd_params.c - Formula Drum's settings (gf_params.h). IDs frozen: append only (test_fd_params
 * freezes them). Layout: globals 0..63, per-track rows from 64 (16 IDs each, 48 rows reserved),
 * external-track rows from 832, voice rows from 2000: layer L's row n at 2000 + (L * 48 + n) * 16
 * (48 rows reserved a layer). The VST3 shell puts engine IDs >= 2000 at 10000 + (id - 2000).
 * Keys follow the family's names where the meaning is the same ("part.level", "part.mute"...).
 */
#include "fd_engine.h"

const char *const fd_model_names[FD_NUM_MODELS] = {"BOOM", "SNAP", "CLAP", "METAL", "MODAL", "TUBE", "FM", "GRIT", "SUB"};
const char *const fd_perf_names[FD_NUM_PERF] = {"Off",      "Stutter 1/4", "Stutter 1/8", "Stutter 1/16",
                                                "Stutter 1/32", "Tape stop", "Filter LP", "Filter HP",
                                                "Crush",    "Reverse",     "Echo throw"};
const float fd_dtime_beats[FD_NUM_DTIMES] = {0.125f, 1.f / 6.f, 0.25f, 1.f / 3.f, 0.375f, 0.5f, 2.f / 3.f, 0.75f, 1.f, 2.f};
const char *const fd_dtime_names[FD_NUM_DTIMES] = {"1/32", "1/16T", "1/16", "1/8T", "1/16D", "1/8", "1/4T", "1/8D", "1/4", "1/2"};
const uint8_t fd_fill_every[FD_NUM_FILLEVERY] = {0, 2, 4, 8, 16};

uint8_t fd_gm_note(uint8_t track) { return gf_gm_drum_note(track); }

static const char *const k_filters[FD_NUM_FILTERS] = {"Off", "LP", "BP", "HP"};
static const char *const k_choke[] = {"Off", "A", "B", "C", "D"};
static const char *const k_fill_every[FD_NUM_FILLEVERY] = {"Off", "2 bars", "4 bars", "8 bars", "16 bars"};
static const char *const k_inputs[FD_NUM_INPUTS] = {"Chromatic", "Drum map"};
static const char *const k_switch[FD_NUM_SWITCHES] = {"End of pattern", "At once"};
static const char *const k_patterns[GF_SEQ_PATTERNS] = {"A1", "A2", "A3", "A4", "A5", "A6", "A7", "A8", "A9", "A10", "A11", "A12", "A13", "A14", "A15", "A16", "B1", "B2", "B3", "B4", "B5", "B6", "B7", "B8", "B9", "B10", "B11", "B12", "B13", "B14", "B15", "B16", "C1", "C2", "C3", "C4", "C5", "C6", "C7", "C8", "C9", "C10", "C11", "C12", "C13", "C14", "C15", "C16", "D1", "D2", "D3", "D4", "D5", "D6", "D7", "D8", "D9", "D10", "D11", "D12", "D13", "D14", "D15", "D16"};

const char *const fd_mod_dest_names[FD_MOD_NDEST] = {
    "Level", "Pan", "Tune", "Punch", "Cutoff", "Reso", "EQ low", "EQ mid", "EQ freq", "EQ high", "Comp thr", "Makeup",
    "Vintage", "Delay", "Dly fb", "Reverb", "Rv size"};
const char *const fd_mod_dest_keys[FD_MOD_NDEST] = {
    "part.level", "part.pan", "track.tune", "track.punch", "track.cutoff", "track.reso", "track.eq.low", "track.eq.mid",
    "track.eq.freq", "track.eq.high", "comp.threshold", "comp.makeup", "track.vintage", "track.delay", "track.delay.fb",
    "track.reverb", "track.reverb.size"};
const char *const fd_mod_mdest_names[FD_MOD_NMDEST] = {"Volume", "Drive", "Comp", "EQ low", "EQ lmid", "EQ hmid", "EQ high", "Perf amt"};
const char *const fd_mod_mdest_keys[FD_MOD_NMDEST] = {"master.volume", "master.drive", "master.comp", "master.eq.low",
                                                      "master.eq.lowmid", "master.eq.highmid", "master.eq.high",
                                                      "perf.amount"};

#define TRACK_ID(n) ((uint16_t)(64 + GF_PARTS * (n)))
#define EXT_ID(n) ((uint16_t)(832 + GF_PARTS * (n)))
#define VID(L, n) FD_VOICE_ID(L, n)
#define VS(L, n) ((uint16_t)(FD_SLOT_VOICE | (L) << 8 | (n)))
#define TS(n) ((uint16_t)(FD_SLOT_TRACK | (n)))
#define XS(n) ((uint16_t)(FD_SLOT_EXT | (n)))
#define GS(n) ((uint16_t)(FD_SLOT_GLOBAL | (n)))
#define G GF_SCOPE_GLOBAL
#define P GF_SCOPE_PART
#define F GF_KIND_FLOAT
#define I GF_KIND_INT
#define T GF_KIND_TOGGLE
#define L GF_KIND_LIST
#define LIN GF_CURVE_LIN
#define EXP GF_CURVE_EXP
#define SQR GF_CURVE_SQR
#define CUBE GF_CURVE_CUBE
#define FAD GF_CURVE_FADER
#define NONE GF_UNIT_NONE
#define PCT GF_UNIT_PCT
#define DB GF_UNIT_DB
#define HZ GF_UNIT_HZ
#define SEC GF_UNIT_SEC
#define ST GF_UNIT_ST
#define NA GF_PF_NOAUTO

/* One voice layer's rows: K "v1", N "Voice 1". */
#define VOICE_ROWS(Ly, K, N)                                                                                              \
    {VID(Ly, 0), VS(Ly, FD_V_ON), K ".on", N " on", "On", P, T, LIN, NONE, 0, 0, 0, 1, (Ly) == 0 ? 1.f : 0.f, NULL},      \
    {VID(Ly, 1), VS(Ly, FD_V_MODEL), K ".model", N " model", "Model", P, L, LIN, NONE, 0, FD_NUM_MODELS, 0,               \
     FD_NUM_MODELS - 1, FD_BOOM, fd_model_names},                                                                       \
    {VID(Ly, 2), VS(Ly, FD_V_TUNE), K ".tune", N " tune", "Tune", P, F, LIN, ST, 0, 0, -36, 36, 0, NULL},                  \
    {VID(Ly, 3), VS(Ly, FD_V_DECAY), K ".decay", N " decay", "Decay", P, F, CUBE, SEC, 0, 0, 0.01f, 8, 0.45f, NULL},      \
    {VID(Ly, 4), VS(Ly, FD_V_SWEEP), K ".sweep", N " pitch sweep", "Sweep", P, F, SQR, ST, 0, 0, 0, 48, 12, NULL},        \
    {VID(Ly, 5), VS(Ly, FD_V_STIME), K ".sweep.time", N " sweep time", "SwpTime", P, F, SQR, SEC, 0, 0, 0.002f, 0.5f,     \
     0.04f, NULL},                                                                                                       \
    {VID(Ly, 6), VS(Ly, FD_V_TONE), K ".tone", N " tone", "Tone", P, F, LIN, PCT, 0, 0, 0, 1, 0.5f, NULL},                 \
    {VID(Ly, 7), VS(Ly, FD_V_COLOR), K ".color", N " color", "Color", P, F, LIN, PCT, 0, 0, 0, 1, 0.5f, NULL},             \
    {VID(Ly, 8), VS(Ly, FD_V_SNAP), K ".snap", N " snap", "Snap", P, F, LIN, PCT, 0, 0, 0, 1, 0.3f, NULL},                 \
    {VID(Ly, 9), VS(Ly, FD_V_DRIVE), K ".drive", N " drive", "Drive", P, F, LIN, PCT, 0, 0, 0, 1, 0.1f, NULL},             \
    {VID(Ly, 10), VS(Ly, FD_V_LEVEL), K ".level", N " level", "Level", P, F, FAD, DB, 0, 0, -60, 6, 0, NULL},              \
    {VID(Ly, 11), VS(Ly, FD_V_PAN), K ".pan", N " pan", "Pan", P, F, LIN, GF_UNIT_PAN, 0, 0, -1, 1, 0, NULL},              \
    {VID(Ly, 12), VS(Ly, FD_V_EQLOW), K ".eq.low", N " EQ low", "Low", P, F, LIN, DB, 0, 0, -15, 15, 0, NULL},             \
    {VID(Ly, 13), VS(Ly, FD_V_EQMID), K ".eq.mid", N " EQ mid", "Mid", P, F, LIN, DB, 0, 0, -15, 15, 0, NULL},             \
    {VID(Ly, 14), VS(Ly, FD_V_EQFREQ), K ".eq.freq", N " EQ mid frequency", "MidFreq", P, F, EXP, HZ, 0, 0, 150, 8000,    \
     1000, NULL},                                                                                                        \
    {VID(Ly, 15), VS(Ly, FD_V_EQHIGH), K ".eq.high", N " EQ high", "High", P, F, LIN, DB, 0, 0, -15, 15, 0, NULL},         \
    {VID(Ly, 16), VS(Ly, FD_V_FTYPE), K ".filter", N " filter", "Filter", P, L, LIN, NONE, 0, FD_NUM_FILTERS, 0,          \
     FD_NUM_FILTERS - 1, FD_FILTER_OFF, k_filters},                                                                      \
    {VID(Ly, 17), VS(Ly, FD_V_CUTOFF), K ".cutoff", N " cutoff", "Cutoff", P, F, EXP, HZ, 0, 0, 30, 18000, 18000, NULL},   \
    {VID(Ly, 18), VS(Ly, FD_V_RESO), K ".reso", N " resonance", "Reso", P, F, LIN, PCT, 0, 0, 0, 1, 0.2f, NULL},           \
    {VID(Ly, 19), VS(Ly, FD_V_VINTAGE), K ".vintage", N " vintage", "Vintage", P, F, LIN, PCT, 0, 0, 0, 1, 0, NULL},       \
    {VID(Ly, 20), VS(Ly, FD_V_DELAY), K ".delay", N " delay", "Delay", P, F, SQR, PCT, 0, 0, 0, 1, 0, NULL},               \
    {VID(Ly, 21), VS(Ly, FD_V_DTIME), K ".delay.time", N " delay time", "DTime", P, L, LIN, NONE, 0, FD_NUM_DTIMES, 0,    \
     FD_NUM_DTIMES - 1, 7, fd_dtime_names},                                                                              \
    {VID(Ly, 22), VS(Ly, FD_V_DFB), K ".delay.fb", N " delay feedback", "DFeedbk", P, F, LIN, PCT, 0, 0, 0, 0.95f, 0.35f, \
     NULL},                                                                                                              \
    {VID(Ly, 23), VS(Ly, FD_V_REVERB), K ".reverb", N " reverb", "Reverb", P, F, SQR, PCT, 0, 0, 0, 1, 0, NULL},           \
    {VID(Ly, 24), VS(Ly, FD_V_RSIZE), K ".reverb.size", N " reverb size", "RSize", P, F, LIN, PCT, 0, 0, 0, 1, 0.5f, NULL}, \
    {VID(Ly, 25), VS(Ly, FD_V_VEL), K ".vel", N " velocity", "Velo", P, F, LIN, PCT, 0, 0, 0, 1, 0.6f, NULL},              \
    {VID(Ly, 26), VS(Ly, FD_V_ATTACK), K ".attack", N " attack", "Attack", P, F, SQR, SEC, 0, 0, 0, 0.1f, 0, NULL},   \
    {VID(Ly, 27), VS(Ly, FD_V_NUDGE), K ".nudge", N " nudge", "Nudge", P, F, LIN, SEC, 0, 0, -FD_NUDGE_MAX, FD_NUDGE_MAX, \
     0, NULL},

static const gf_param_t k_params[] = {
    /* master */
    {0, GS(FD_G_VOLUME), "master.volume", "Master volume", "Master", G, F, FAD, DB, 0, 0, -60, 6, 0, NULL},
    {1, GS(FD_G_DRIVE), "master.drive", "Master drive", "Drive", G, F, LIN, PCT, 0, 0, 0, 1, 0.1f, NULL},
    {2, GS(FD_G_COMP), "master.comp", "Master compressor", "Comp", G, F, LIN, PCT, 0, 0, 0, 1, 0.25f, NULL},
    {3, GS(FD_G_EQLOW), "master.eq.low", "Master EQ low", "Low", G, F, LIN, DB, 0, 0, -12, 12, 0, NULL},
    {4, GS(FD_G_EQLMID), "master.eq.lowmid", "Master EQ low mid", "LowMid", G, F, LIN, DB, 0, 0, -12, 12, 0, NULL},
    {5, GS(FD_G_EQHMID), "master.eq.highmid", "Master EQ high mid", "HighMid", G, F, LIN, DB, 0, 0, -12, 12, 0, NULL},
    {6, GS(FD_G_EQHIGH), "master.eq.high", "Master EQ high", "High", G, F, LIN, DB, 0, 0, -12, 12, 0, NULL},
    /* the sequencer */
    {7, GS(FD_G_PLAY), "seq.play", "Play", "Play", G, T, LIN, NONE, 0, 0, 0, 1, 0, NULL},
    {8, GS(FD_G_BPM), "seq.bpm", "Tempo (own)", "BPM", G, F, LIN, NONE, 0, 0, 40, 300, 120, NULL},
    {9, GS(FD_G_SWING), "seq.swing", "Swing", "Swing", G, F, LIN, PCT, 0, 0, 0.5f, 0.75f, 0.5f, NULL},
    {10, GS(FD_G_PATTERN), "seq.pattern", "Pattern", "Pattern", G, L, LIN, NONE, 0, GF_SEQ_PATTERNS, 0,
     GF_SEQ_PATTERNS - 1, 0, k_patterns},
    {11, GS(FD_G_FILL), "seq.fill", "Fill", "Fill", G, T, LIN, NONE, 0, 0, 0, 1, 0, NULL},
    {12, GS(FD_G_FILLEVERY), "fill.every", "Fill every", "FillEvr", G, L, LIN, NONE, 0, FD_NUM_FILLEVERY, 0,
     FD_NUM_FILLEVERY - 1, 0, k_fill_every},
    {13, GS(FD_G_FILLSTYLE), "fill.style", "Fill style", "FillSty", G, F, LIN, PCT, 0, 0, 0, 1, 0.6f, NULL},
    {14, GS(FD_G_REC), "seq.rec", "Record", "Rec", G, T, LIN, NONE, NA, 0, 0, 1, 0, NULL},
    {15, GS(FD_G_RECQ), "rec.quantize", "Record quantize", "Quant", G, F, LIN, PCT, 0, 0, 0, 1, 1, NULL},
    {16, GS(FD_G_PERF), "perf.fx", "Performance FX", "PerfFX", G, L, LIN, NONE, 0, FD_NUM_PERF, 0, FD_NUM_PERF - 1, 0,
     fd_perf_names},
    {17, GS(FD_G_PERFAMT), "perf.amount", "Performance FX amount", "PerfAmt", G, F, LIN, PCT, 0, 0, 0, 1, 0.7f, NULL},
    {18, GS(FD_G_INPUT), "input.map", "MIDI in", "MidiIn", G, L, LIN, NONE, 0, FD_NUM_INPUTS, 0, FD_NUM_INPUTS - 1,
     FD_INPUT_CHROMATIC, k_inputs},
    {19, GS(FD_G_SWITCH), "seq.switch", "Pattern change", "Switch", G, L, LIN, NONE, 0, FD_NUM_SWITCHES, 0,
     FD_NUM_SWITCHES - 1, FD_SWITCH_END, k_switch},
    {20, GS(FD_G_KIT), "kit", "Kit", "Kit", G, L, LIN, NONE, NA, FD_KIT_COUNT, 0, FD_KIT_COUNT - 1, 0, fd_kit_names},
    /* tracks: mixer */
    {TRACK_ID(0), TS(FD_T_LEVEL), "part.level", "Level", "Level", P, F, FAD, DB, 0, 0, -60, 6, 0, NULL},
    {TRACK_ID(1), TS(FD_T_PAN), "part.pan", "Pan", "Pan", P, F, LIN, GF_UNIT_PAN, 0, 0, -1, 1, 0, NULL},
    {TRACK_ID(2), TS(FD_T_MUTE), "part.mute", "Mute", "Mute", P, T, LIN, NONE, 0, 0, 0, 1, 0, NULL},
    {TRACK_ID(3), TS(FD_T_SOLO), "part.solo", "Solo", "Solo", P, T, LIN, NONE, 0, 0, 0, 1, 0, NULL},
    {TRACK_ID(4), TS(FD_T_ON), "part.on", "Enabled", "On", P, T, LIN, NONE, 0, 0, 0, 1, 1, NULL},
    {TRACK_ID(5), TS(FD_T_SAFE), "part.safe", "Solo safe", "Safe", P, T, LIN, NONE, 0, 0, 0, 1, 0, NULL},
    {TRACK_ID(6), TS(FD_T_PATCH), "part.patch", "Sound", "Sound", P, L, LIN, NONE, NA, FD_SOUND_COUNT, 0,
     FD_SOUND_COUNT - 1, 0, fd_sound_names},
    /* tracks: the sound */
    {TRACK_ID(7), TS(FD_T_TUNE), "track.tune", "Track tune", "Tune", P, F, LIN, ST, 0, 0, -24, 24, 0, NULL},
    {TRACK_ID(8), TS(FD_T_PUNCH), "track.punch", "Punch", "Punch", P, F, LIN, PCT, 0, 0, 0, 1, 0, NULL},
    {TRACK_ID(9), TS(FD_T_EQLOW), "track.eq.low", "EQ low", "Low", P, F, LIN, DB, 0, 0, -15, 15, 0, NULL},
    {TRACK_ID(10), TS(FD_T_EQMID), "track.eq.mid", "EQ mid", "Mid", P, F, LIN, DB, 0, 0, -15, 15, 0, NULL},
    {TRACK_ID(11), TS(FD_T_EQFREQ), "track.eq.freq", "EQ mid frequency", "MidFreq", P, F, EXP, HZ, 0, 0, 150, 8000, 1000, NULL},
    {TRACK_ID(12), TS(FD_T_EQHIGH), "track.eq.high", "EQ high", "High", P, F, LIN, DB, 0, 0, -15, 15, 0, NULL},
    {TRACK_ID(13), TS(FD_T_CTHRESH), "comp.threshold", "Compressor threshold", "Thresh", P, F, LIN, DB, 0, 0, -40, 0, -12, NULL},
    {TRACK_ID(14), TS(FD_T_CRATIO), "comp.ratio", "Compressor ratio", "Ratio", P, F, EXP, NONE, 0, 0, 1, 20, 1, NULL},
    {TRACK_ID(15), TS(FD_T_CATTACK), "comp.attack", "Compressor attack", "Attack", P, F, SQR, SEC, 0, 0, 0.0002f, 0.1f, 0.005f, NULL},
    {TRACK_ID(16), TS(FD_T_CRELEASE), "comp.release", "Compressor release", "Release", P, F, SQR, SEC, 0, 0, 0.01f, 1, 0.12f, NULL},
    {TRACK_ID(17), TS(FD_T_CMAKEUP), "comp.makeup", "Compressor makeup", "Makeup", P, F, LIN, DB, 0, 0, 0, 24, 0, NULL},
    {TRACK_ID(18), TS(FD_T_FTYPE), "track.filter", "Filter", "Filter", P, L, LIN, NONE, 0, FD_NUM_FILTERS, 0,
     FD_NUM_FILTERS - 1, FD_FILTER_OFF, k_filters},
    {TRACK_ID(19), TS(FD_T_CUTOFF), "track.cutoff", "Cutoff", "Cutoff", P, F, EXP, HZ, 0, 0, 30, 18000, 18000, NULL},
    {TRACK_ID(20), TS(FD_T_RESO), "track.reso", "Resonance", "Reso", P, F, LIN, PCT, 0, 0, 0, 1, 0.2f, NULL},
    {TRACK_ID(21), TS(FD_T_VINTAGE), "track.vintage", "Vintage", "Vintage", P, F, LIN, PCT, 0, 0, 0, 1, 0, NULL},
    {TRACK_ID(22), TS(FD_T_DELAY), "track.delay", "Delay", "Delay", P, F, SQR, PCT, 0, 0, 0, 1, 0, NULL},
    {TRACK_ID(23), TS(FD_T_DTIME), "track.delay.time", "Delay time", "DTime", P, L, LIN, NONE, 0, FD_NUM_DTIMES, 0,
     FD_NUM_DTIMES - 1, 7, fd_dtime_names},
    {TRACK_ID(24), TS(FD_T_DFB), "track.delay.fb", "Delay feedback", "DFeedbk", P, F, LIN, PCT, 0, 0, 0, 0.95f, 0.35f, NULL},
    {TRACK_ID(25), TS(FD_T_REVERB), "track.reverb", "Reverb", "Reverb", P, F, SQR, PCT, 0, 0, 0, 1, 0, NULL},
    {TRACK_ID(26), TS(FD_T_RSIZE), "track.reverb.size", "Reverb size", "RSize", P, F, LIN, PCT, 0, 0, 0, 1, 0.5f, NULL},
    {TRACK_ID(27), TS(FD_T_RDAMP), "track.reverb.damp", "Reverb damping", "RDamp", P, F, LIN, PCT, 0, 0, 0, 1, 0.4f, NULL},
    {TRACK_ID(28), TS(FD_T_CHOKE), "track.choke", "Choke group", "Choke", P, L, LIN, NONE, 0, 5, 0, 4, 0, k_choke},
    {TRACK_ID(29), TS(FD_T_NOTE), "track.note", "MIDI note (drum map)", "Note", P, I, LIN, NONE, GF_PF_DEF_GM, 0, 0, 127, 36, NULL},
    {TRACK_ID(30), TS(FD_T_ACCENT), "track.accent", "Accent", "Accent", P, F, LIN, PCT, 0, 0, 0, 1, 0.5f, NULL},
    /* external tracks (sequencer tracks 17..32) */
    {EXT_ID(0), XS(FD_X_PORT), "ext.port", "External port", "Port", P, I, LIN, NONE, 0, 0, 1, 8, 1, NULL},
    {EXT_ID(1), XS(FD_X_CHANNEL), "ext.channel", "External channel", "Channel", P, I, LIN, NONE, GF_PF_DEF_INST, 0, 1, 16, 1, NULL},
    {EXT_ID(2), XS(FD_X_NOTE), "ext.note", "External note", "Note", P, I, LIN, NONE, 0, 0, 0, 127, 60, NULL},
    {EXT_ID(3), XS(FD_X_MUTE), "ext.mute", "External mute", "Mute", P, T, LIN, NONE, 0, 0, 0, 1, 0, NULL},
    {EXT_ID(4), XS(FD_X_SOLO), "ext.solo", "External solo", "Solo", P, T, LIN, NONE, 0, 0, 0, 1, 0, NULL},
    {EXT_ID(5), XS(FD_X_ON), "ext.on", "External enabled", "On", P, T, LIN, NONE, 0, 0, 0, 1, 1, NULL},
    {EXT_ID(6), XS(FD_X_SAFE), "ext.safe", "External solo safe", "Safe", P, T, LIN, NONE, 0, 0, 0, 1, 0, NULL},
    {EXT_ID(7), XS(FD_X_LEVEL), "ext.level", "External velocity", "Velo", P, F, LIN, PCT, 0, 0, 0, 1.5f, 1, NULL},
    /* voices */
    VOICE_ROWS(0, "v1", "Voice 1")
    VOICE_ROWS(1, "v2", "Voice 2")
    VOICE_ROWS(2, "v3", "Voice 3")
    VOICE_ROWS(3, "v4", "Voice 4")
    /* audio-reactive modulation (gf_mod.h): 4 slots per track, then 4 on the master (not part of a sound) */
    GF_MOD_PART_ROWS(VID(3, FD_NVP), TS(FD_T_MOD0), GF_MOD_NSRC_DRUM, gf_mod_src_drum, FD_MOD_NDEST, fd_mod_dest_names),
    GF_MOD_MASTER_ROWS(VID(3, FD_NVP) + GF_PARTS * GF_MOD_NROWS, GS(FD_G_MOD0), GF_MOD_NSRC_DRUM, gf_mod_src_drum,
                       FD_MOD_NMDEST, fd_mod_mdest_names),
    /* mixer: a pre-fader copy of the track to Out 2..8 (it stays in the main mix: a sidechain key) */
    {VID(3, FD_NVP) + GF_PARTS * GF_MOD_NROWS + GF_MOD_NROWS, TS(FD_T_OUT), "part.output", "Copy to out", "CopyOut", GF_SCOPE_PART, GF_KIND_LIST, GF_CURVE_LIN, GF_UNIT_NONE, GF_PF_NOAUTO, GF_OUT_NAMES_COUNT, 0, GF_OUT_NAMES_COUNT - 1, 0, gf_out_names},
};

const gf_param_table_t fd_params = {k_params, sizeof k_params / sizeof k_params[0],
                                    VID(3, FD_NVP) + GF_PARTS * GF_MOD_NROWS + GF_MOD_NROWS + GF_PARTS};

bool fd_param_in_sound(const gf_param_t *p)
{
    if (p->scope != GF_SCOPE_PART) return false;
    uint16_t kind = p->slot & 0xF000u;
    if (kind == FD_SLOT_VOICE) return true;
    if (kind != FD_SLOT_TRACK) return false;
    switch (p->slot & 0xFFu) {
    case FD_T_LEVEL: case FD_T_PAN: case FD_T_MUTE: case FD_T_SOLO: case FD_T_ON: case FD_T_SAFE: case FD_T_PATCH:
    case FD_T_NOTE: return false;
    default: return (p->slot & 0xFFu) < FD_T_MOD0; /* modulation belongs to the song, not the sound */
    }
}
