/* test_preset.c - gf_preset: blobs and SysEx round trips, with midi-ranger's settings inside. */
#include <stdlib.h>
#include <string.h>

#include "fb_engine.h"
#include "gf_host.h"
#include "gf_preset.h"
#include "params.h"
#include "settings.h"
#include "test.h"

typedef struct {
    float v[2][2048];
    int sets;
} vals_t;

static float get(void *ctx, uint8_t t, uint16_t id) { return ((vals_t *)ctx)->v[t][id]; }
static void set(void *ctx, uint8_t t, uint16_t id, float plain)
{
    ((vals_t *)ctx)->v[t][id] = plain;
    ((vals_t *)ctx)->sets++;
}

static int extra_seen;
static size_t extra_w(void *ctx, uint8_t *buf, size_t cap)
{
    (void)ctx;
    if (cap < 3) return 0;
    buf[0] = 'K', buf[1] = 'M', buf[2] = 7;
    return 3;
}
static bool extra_r(void *ctx, const uint8_t *buf, size_t len)
{
    (void)ctx;
    extra_seen = len == 3 && buf[2] == 7;
    return true;
}

static void defaults(vals_t *x, const gf_preset_io_t *io)
{
    for (int t = 0; t < 2; t++) {
        for (size_t i = 0; i < io->table[t]->count; i++) {
            const gf_param_t *p = &io->table[t]->params[i];
            for (uint8_t k = 0; k < gf_param_instances(p); k++) x->v[t][p->id + k] = gf_param_default(p, k);
        }
    }
}

static uint16_t fid(const char *key, int inst) { return gf_param_edit_id(gf_param_by_key(&fb_params, key), (uint8_t)inst); }

static void test_round_trip(void)
{
    static vals_t a, b;
    gf_preset_io_t io = {"supersaw", {&fb_params, &gf_host_params}, &a, get, set, extra_w, extra_r, NULL, NULL};
    defaults(&a, &io);
    a.v[0][fid("filter.cutoff", 3)] = 1234;
    a.v[0][fid("osc.saws", 0)] = 1;
    a.v[0][fid("master.volume", 0)] = -12;
    a.v[0][fid("part.pan", 15)] = -0.5f;
    a.v[1][gf_param_by_key(&gf_host_params, "ranger.on")->id] = 1;
    a.v[1][gf_param_edit_id(gf_param_by_key(&gf_host_params, "part.channel"), 2)] = 0;
    app_config_t ranger;
    param_default_config(&ranger);
    ranger.chord.parts[1].rhythm = CHORD_RHYTHM_DOWN;
    ranger.dest_count = 1;
    ranger.dest[0] = (app_dest_t){0, 1, 0, 0};
    static uint8_t blob[GF_PRESET_MAX];
    size_t n = gf_preset_write(&io, "CYBER_FUZZ_01", &ranger, blob, sizeof blob);
    CHECK(n > 0);
    CHECK(n < 2048); /* sparse: only what's changed, plus midi-ranger's blob */

    gf_preset_io_t in = io;
    in.ctx = &b;
    memset(&b, 0, sizeof b);
    for (int t = 0; t < 2; t++) for (int i = 0; i < 2048; i++) b.v[t][i] = 12345; /* garbage before */
    char name[GF_PRESET_NAME_MAX];
    app_config_t got;
    param_default_config(&got);
    bool has = false;
    CHECK(gf_preset_read(&in, blob, n, name, &got, &has));
    CHECK(strcmp(name, "CYBER_FUZZ_01") == 0);
    CHECK(extra_seen);
    CHECK(has);
    CHECK_EQ(got.chord.parts[1].rhythm, CHORD_RHYTHM_DOWN);
    CHECK_EQ(got.dest_count, 1);
    /* every setting: its value back (to 16-bit resolution), defaults where nothing was stored */
    for (int t = 0; t < 2; t++) {
        for (size_t i = 0; i < io.table[t]->count; i++) {
            const gf_param_t *p = &io.table[t]->params[i];
            for (uint8_t k = 0; k < gf_param_instances(p); k++) {
                double want = gf_param_to_norm(p, a.v[t][p->id + k]), have = gf_param_to_norm(p, b.v[t][p->id + k]);
                if (have - want > 2e-5 || want - have > 2e-5) {
                    printf("        %s[%d]: %g != %g\n", p->key, k, b.v[t][p->id + k], a.v[t][p->id + k]);
                    CHECK(0);
                }
            }
        }
    }
    /* another engine's preset is refused, and nothing is touched */
    gf_preset_io_t other = in;
    other.engine = "oberheim";
    b.sets = 0;
    CHECK(!gf_preset_read(&other, blob, n, NULL, NULL, NULL));
    CHECK_EQ(b.sets, 0);
    /* corrupt or truncated */
    CHECK(!gf_preset_read(&in, blob, 2, NULL, NULL, NULL));
    CHECK(!gf_preset_read(&in, blob, n - 1, NULL, NULL, NULL));
    blob[0] = 'X';
    CHECK(!gf_preset_read(&in, blob, n, NULL, NULL, NULL));
}

static void test_sysex(void)
{
    static uint8_t blob[GF_PRESET_MAX], back[GF_PRESET_MAX], syx[GF_PRESET_SYSEX_MAX + 64];
    uint32_t r = 7;
    size_t n = 1500; /* 3 chunks */
    for (size_t i = 0; i < n; i++) blob[i] = (uint8_t)((r = r * 1103515245u + 12345u) >> 16);
    size_t m = gf_preset_to_sysex(blob, n, syx, sizeof syx);
    CHECK(m > 0);
    for (size_t i = 0; i < m; i++) {
        if (syx[i] != 0xF0 && syx[i] != 0xF7) CHECK(syx[i] < 0x80); /* 7-bit clean */
    }
    CHECK_EQ(gf_preset_from_sysex(syx, m, back, sizeof back), n);
    CHECK(memcmp(blob, back, n) == 0);
    /* other SysEx around it (midi-ranger's own messages) is skipped */
    static uint8_t mixed[GF_PRESET_SYSEX_MAX + 64];
    uint8_t mr[] = {0xF0, 0x7D, 'M', 'R', 0x02, 0, 0, 1, 0x10, 0xF7};
    memcpy(mixed, mr, sizeof mr);
    memcpy(mixed + sizeof mr, syx, m);
    memcpy(mixed + sizeof mr + m, mr, sizeof mr);
    CHECK_EQ(gf_preset_from_sysex(mixed, m + 2 * sizeof mr, back, sizeof back), n);
    /* a missing chunk: nothing */
    CHECK_EQ(gf_preset_from_sysex(syx, m / 2, back, sizeof back), 0);
}

void run_preset_tests(void)
{
    RUN_TEST(test_round_trip);
    RUN_TEST(test_sysex);
}
