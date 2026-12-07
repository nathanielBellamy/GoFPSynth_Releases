#include "test.h"

int g_test_failures;
int g_test_checks;

void run_gf_params_tests(void);
void run_preset_tests(void);
void run_scene_host_tests(void);
void run_fb_params_tests(void);
void run_engine_tests(void);
void run_voices_tests(void);
void run_sound_tests(void);
void run_host_tests(void);
void run_keymap_tests(void);
void run_board_tests(void);
void run_conformance_tests(void);
void run_gnomerheim_tests(void);
void run_gn_params_tests(void);
void run_seq_tests(void);
void run_fd_params_tests(void);
void run_formula_drum_tests(void);
void run_mod_tests(void);

int main(void)
{
    run_gf_params_tests();
    run_fb_params_tests();
    run_preset_tests();
    run_scene_host_tests();
    run_engine_tests();
    run_voices_tests();
    run_keymap_tests();
    run_sound_tests();
    run_host_tests();
    run_board_tests();
    run_conformance_tests();
    run_gn_params_tests();
    run_gnomerheim_tests();
    run_seq_tests();
    run_fd_params_tests();
    run_formula_drum_tests();
    run_mod_tests();
    printf("%d checks, %d failures\n", g_test_checks, g_test_failures);
    return g_test_failures ? 1 : 0;
}
