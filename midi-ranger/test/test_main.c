#include "test.h"

int g_test_failures;
int g_test_checks;

void run_parser_tests(void);
void run_chord_tests(void);
void run_router_tests(void);
void run_plugin_tests(void);
void run_voicing_tests(void);
void run_transport_tests(void);
void run_arp_tests(void);
void run_ensemble_tests(void);
void run_echo_tests(void);
void run_detect_tests(void);
void run_feel_tests(void);
void run_clock_tests(void);
void run_settings_tests(void);
void run_params_tests(void);
void run_chance_tests(void);
void run_vintage_tests(void);
void run_pattern_tests(void);
void run_fm1_tests(void);
void run_ui_tests(void);
void run_dests_tests(void);
void run_scenes_tests(void);
void run_song_tests(void);

int main(void)
{
    run_parser_tests();
    run_voicing_tests();
    run_chord_tests();
    run_router_tests();
    run_plugin_tests();
    run_transport_tests();
    run_arp_tests();
    run_ensemble_tests();
    run_echo_tests();
    run_detect_tests();
    run_feel_tests();
    run_clock_tests();
    run_settings_tests();
    run_params_tests();
    run_chance_tests();
    run_vintage_tests();
    run_pattern_tests();
    run_fm1_tests();
    run_ui_tests();
    run_dests_tests();
    run_scenes_tests();
    run_song_tests();
    printf("\n%d checks, %d failures\n", g_test_checks, g_test_failures);
    return g_test_failures ? 1 : 0;
}
