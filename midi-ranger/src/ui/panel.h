/*
 * panel.h - The hands-on control panel (M16), portable: one implementation for
 * the STM32 box, the M-VAVE FM-1 (plan/03) and the VST3 "Panel" view.
 *
 * Controls (the FM-1's own layout, which the STM32 panel copies):
 *   encoder 0         part select (K1): which part the knobs edit ("edit.part")
 *   encoders 1..5     the page's 5 knobs (K2..K6)
 *   encoder 6         page select (wraps)
 *
 * Every page has up to 5 settings from the parameter table (R6), looked up by
 * key. Per-out settings follow the selected part; global ones don't. The panel
 * holds no settings itself: it reads and writes them through the host
 * callbacks, so the platform decides what an edit does (the plug-in: host
 * parameters, so its own controls follow; firmware: app_set_param). Values are
 * parameter indexes. The only panel state is the page and the knob last touched.
 *
 * Output is a view model (mr_panel_view_t): page title, part, 5 name/value
 * cells laid out like the knobs, a status line. Each platform draws it its
 * own way (128x64 OLED, the FM-1's 240x240 colour screen, VSTGUI).
 *
 * C11, no heap, no hardware.
 */
#ifndef MR_PANEL_H
#define MR_PANEL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "app.h"
#include "chord.h"
#include "params.h"

#define MR_PANEL_KNOBS 5
#define MR_PANEL_ENC_PART 0
#define MR_PANEL_ENC_PAGE 6
#define MR_PANEL_ENCODERS 7
#define MR_PANEL_NO_CELL 0xFFu

/* What a page edits: global settings, the selected part's (it shows its name), or
 * the selected part's destinations (the Dest page, no keys; see below). */
enum { MR_PANEL_GLOBAL, MR_PANEL_PART, MR_PANEL_DEST };

/* One page: a title and the parameter keys under knobs 1..5 (NULL = unused). */
typedef struct {
    const char *title; /* <= 8 chars */
    uint8_t kind;      /* MR_PANEL_GLOBAL / PART / DEST */
    const char *keys[MR_PANEL_KNOBS];
} mr_panel_page_t;

/*
 * The Dest page (plan/04 D4): where the selected part plays. A cursor sits on one
 * (port, channel); the knobs:
 *   K2 Port      the destination ports (host port_name)
 *   K3 Channel   1..16 (+ what listens there: host channel_name, e.g. the FM-1's "T3")
 *   K4 Plays     right = on, left = off (and which other parts play there too)
 *   K5 Octave    -3..+3, when it plays
 *   K6 Dests     steps through the part's destinations: "2/3"
 * The cursor starts on the part's first destination.
 */
enum { MR_PANEL_DEST_PORT, MR_PANEL_DEST_CHANNEL, MR_PANEL_DEST_PLAYS, MR_PANEL_DEST_OCTAVE, MR_PANEL_DEST_BROWSE };

size_t mr_panel_page_count(void);
const mr_panel_page_t *mr_panel_page_at(size_t i);

/* What the panel needs from the platform. `status` may be NULL. */
typedef struct {
    void *ctx;
    uint8_t (*get)(void *ctx, uint16_t id);               /* a parameter's index */
    void (*set)(void *ctx, uint16_t id, uint8_t index);   /* an edit */
    size_t (*status)(void *ctx, char *buf, size_t cap);   /* e.g. the chord: "Dm7" */
    /* The Dest page; `dests` NULL = no destinations (the page shows nothing). The
     * edits work like app_dest_toggle / app_dest_octave on the host's list. */
    const app_dest_t *(*dests)(void *ctx, uint8_t *count);
    void (*dest_toggle)(void *ctx, uint8_t part, uint8_t port, uint8_t channel);
    void (*dest_octave)(void *ctx, uint8_t part, uint8_t port, uint8_t channel, int delta);
    /* A port's name ("USB"); 0 = not a destination port. */
    size_t (*port_name)(void *ctx, uint8_t port, char *buf, size_t cap);
    /* Optional: what listens on (port, channel), e.g. "T3"; 0 = nothing to say. */
    size_t (*channel_name)(void *ctx, uint8_t port, uint8_t channel, char *buf, size_t cap);
} mr_panel_host_t;

#define MR_PANEL_MAX_PAGES 16

typedef struct {
    mr_panel_host_t host;
    uint8_t page;
    uint8_t touched; /* the cell last edited, or MR_PANEL_NO_CELL */
    const param_desc_t *desc[MR_PANEL_MAX_PAGES][MR_PANEL_KNOBS]; /* resolved keys */
    const param_desc_t *edit_part;
    /* The Dest page's cursor, for part dest_part (another part: its first destination). */
    uint8_t dest_part, dest_port, dest_channel;
} mr_panel_t;

typedef struct {
    char name[10];   /* the parameter's short name */
    char value[20];  /* its value, formatted */
    uint16_t id;     /* the parameter instance the knob edits */
    uint8_t index;   /* where the value sits in 0..count-1 */
    uint8_t count;
    bool used;
} mr_panel_cell_t;

typedef struct {
    char title[10];  /* the page's */
    char part[12];   /* the selected part: "Part 2" */
    char status[24]; /* host status line (the chord), "" if none */
    bool part_page;
    uint8_t page, pages;
    uint8_t part_index, parts;
    uint8_t touched;
    bool dest_page;  /* the cells are the Dest page's (their id means nothing) */
    mr_panel_cell_t cell[MR_PANEL_KNOBS];
} mr_panel_view_t;

void mr_panel_init(mr_panel_t *p, const mr_panel_host_t *host);

/* Input. delta: encoder detents (acceleration is the platform's business). */
void mr_panel_encoder(mr_panel_t *p, uint8_t encoder, int delta);
void mr_panel_set_page(mr_panel_t *p, uint8_t page);
void mr_panel_select_part(mr_panel_t *p, uint8_t part); /* 0-based */

uint8_t mr_panel_part(const mr_panel_t *p);  /* the selected part, 0-based */
uint8_t mr_panel_parts(const mr_panel_t *p); /* parts there are (PARAM_PARTS) */

void mr_panel_view(const mr_panel_t *p, mr_panel_view_t *v);

/* UNSOLO ALL / UNMUTE ALL by host edits (a platform's buttons, like Fuzz Buck's):
 * the parts soloed (solo) or muted (!solo), bit n = Part n + 1. Toggle: any set = clear them
 * all and remember them in *memory; none = set the remembered ones again. */
uint16_t mr_panel_mix_mask(const mr_panel_host_t *h, bool solo);
void mr_panel_mix_toggle(const mr_panel_host_t *h, uint16_t *memory, bool solo);

/* Dedicated top-level HOLD button (VST3 Panel, STM32 hardware): reads / toggles "latch". */
bool mr_panel_hold_get(const mr_panel_host_t *h);
bool mr_panel_hold_toggle(const mr_panel_host_t *h);

/* "C", "Dm7", "F#maj7", "A#m7b5"... (sharps), "-" for silence. A diatonic-reach
 * inversion shift is appended: "C +2". Always NUL-terminated; returns the length. */
size_t mr_panel_chord_name(const chord_harmony_t *h, char *buf, size_t cap);

#endif /* MR_PANEL_H */
