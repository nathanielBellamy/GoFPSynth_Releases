#include "midi_parser.h"
#include "test.h"

typedef struct {
    midi_parse_result_t r;
    midi_msg_t m;
} ev_t;

/* Feed bytes, collect every non-NONE event. */
static int feed_all(const uint8_t *bytes, int n, ev_t *evs)
{
    midi_parser_t p;
    midi_parser_init(&p);
    int count = 0;
    for (int i = 0; i < n; i++) {
        midi_msg_t m = {0, 0, 0};
        midi_parse_result_t r = midi_parser_feed(&p, bytes[i], &m);
        if (r != MIDI_PARSE_NONE) {
            evs[count].r = r;
            evs[count].m = m;
            count++;
        }
    }
    return count;
}

static void test_note_on(void)
{
    const uint8_t in[] = {0x90, 60, 100};
    ev_t ev[4];
    CHECK_EQ(feed_all(in, 3, ev), 1);
    CHECK_EQ(ev[0].r, MIDI_PARSE_MSG);
    CHECK_EQ(ev[0].m.status, 0x90);
    CHECK_EQ(ev[0].m.data1, 60);
    CHECK_EQ(ev[0].m.data2, 100);
}

static void test_running_status(void)
{
    const uint8_t in[] = {0x91, 60, 100, 64, 90, 67, 0};
    ev_t ev[4];
    CHECK_EQ(feed_all(in, sizeof in, ev), 3);
    CHECK_EQ(ev[1].m.status, 0x91);
    CHECK_EQ(ev[1].m.data1, 64);
    CHECK_EQ(ev[2].m.data1, 67);
    CHECK_EQ(ev[2].m.data2, 0);
}

static void test_realtime_interleaved(void)
{
    /* Clock in the middle of a note-on must not disturb it. */
    const uint8_t in[] = {0x90, 0xF8, 60, 0xFA, 100};
    ev_t ev[4];
    CHECK_EQ(feed_all(in, sizeof in, ev), 3);
    CHECK_EQ(ev[0].m.status, 0xF8);
    CHECK_EQ(ev[1].m.status, 0xFA);
    CHECK_EQ(ev[2].m.status, 0x90);
    CHECK_EQ(ev[2].m.data1, 60);
    CHECK_EQ(ev[2].m.data2, 100);
}

static void test_two_byte_messages(void)
{
    const uint8_t in[] = {0xC2, 5, 7, 0xD0, 33};
    ev_t ev[4];
    CHECK_EQ(feed_all(in, sizeof in, ev), 3);
    CHECK_EQ(ev[0].m.status, 0xC2);
    CHECK_EQ(ev[0].m.data1, 5);
    CHECK_EQ(ev[1].m.data1, 7); /* running status on program change */
    CHECK_EQ(ev[2].m.status, 0xD0);
}

static void test_sysex_streams_through(void)
{
    const uint8_t in[] = {0xF0, 0x7E, 0xF8, 0x01, 0xF7, 0x90, 60, 1};
    ev_t ev[8];
    CHECK_EQ(feed_all(in, sizeof in, ev), 6);
    CHECK_EQ(ev[0].r, MIDI_PARSE_SYSEX);
    CHECK_EQ(ev[0].m.status, 0xF0);
    CHECK_EQ(ev[1].m.status, 0x7E);
    CHECK_EQ(ev[2].r, MIDI_PARSE_MSG); /* clock inside sysex */
    CHECK_EQ(ev[3].m.status, 0x01);
    CHECK_EQ(ev[4].m.status, 0xF7);
    CHECK_EQ(ev[5].r, MIDI_PARSE_MSG);
}

static void test_system_common_clears_running_status(void)
{
    const uint8_t in[] = {0x90, 60, 100, 0xF2, 0x10, 0x20, 61, 100};
    ev_t ev[4];
    CHECK_EQ(feed_all(in, sizeof in, ev), 2); /* trailing data bytes are orphans */
    CHECK_EQ(ev[1].m.status, 0xF2);
    CHECK_EQ(ev[1].m.data1, 0x10);
    CHECK_EQ(ev[1].m.data2, 0x20);
}

static void test_orphan_data_ignored(void)
{
    const uint8_t in[] = {60, 100, 0x80, 60, 0};
    ev_t ev[4];
    CHECK_EQ(feed_all(in, sizeof in, ev), 1);
    CHECK_EQ(ev[0].m.status, 0x80);
}

void run_parser_tests(void)
{
    printf("parser\n");
    RUN_TEST(test_note_on);
    RUN_TEST(test_running_status);
    RUN_TEST(test_realtime_interleaved);
    RUN_TEST(test_two_byte_messages);
    RUN_TEST(test_sysex_streams_through);
    RUN_TEST(test_system_common_clears_running_status);
    RUN_TEST(test_orphan_data_ignored);
}
