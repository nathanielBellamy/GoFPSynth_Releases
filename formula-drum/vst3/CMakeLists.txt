# Formula Drum (formula-drum/plan.md) as a VST3 instrument: the family shell + its own editor
# (formula-drum/images/vst3_gui_reference.jpg). ctest: smoke host, editor snapshots
# (build/vst3-debug/formula-drum-editor.png, formula-drum-page0..5.png, a pattern playing: pages 0..3 the
# drawer's (TRACK mode), 4 = PERFORM mode, 5 = MIX mode (tracks 1-16), 6 = the drawer's MOD page; formula-drum-mix2.png: MIX, tracks 17-32).
gf_add_synth_vst3(formula-drum-vst3
    NAME "formula-drum"
    ID "dev.gofpsynth.formula-drum.vst3"
    SOURCES fd_vst3.cpp
    RESOURCES ${CMAKE_CURRENT_SOURCE_DIR}/resource/formula-drum-logo.png
    LIBS fd_core
)
add_dependencies(gf_vst3_smoke formula-drum-vst3)
add_test(NAME formula_drum_vst3_smoke COMMAND gf_vst3_smoke $<TARGET_BUNDLE_DIR:formula-drum-vst3>)
# its drum map: kick, snare, closed hat; no midi-ranger (no arp to test)
set_tests_properties(formula_drum_vst3_smoke PROPERTIES ENVIRONMENT "GF_SMOKE_CHORD=36,38,42;GF_SMOKE_KEY=38;GF_SMOKE_NOTE=36;GF_SMOKE_NO_RANGER=1")
if(APPLE)
    add_dependencies(gf_vst3_snapshot formula-drum-vst3)
    add_test(NAME formula_drum_vst3_editor COMMAND gf_vst3_snapshot $<TARGET_BUNDLE_DIR:formula-drum-vst3>
        ${CMAKE_BINARY_DIR}/formula-drum-editor.png)
    set_tests_properties(formula_drum_vst3_editor PROPERTIES ENVIRONMENT "GF_PLAY=1;GF_PARAMS=Play=1")
    foreach(page 0 1 2 3 4 5 6)
        add_test(NAME formula_drum_vst3_editor_page${page} COMMAND gf_vst3_snapshot $<TARGET_BUNDLE_DIR:formula-drum-vst3>
            ${CMAKE_BINARY_DIR}/formula-drum-page${page}.png)
        set_tests_properties(formula_drum_vst3_editor_page${page} PROPERTIES ENVIRONMENT "GF_DRAWER_PAGE=${page};GF_PLAY=1;GF_PARAMS=Play=1")
    endforeach()
    add_test(NAME formula_drum_vst3_editor_mix2 COMMAND gf_vst3_snapshot $<TARGET_BUNDLE_DIR:formula-drum-vst3>
        ${CMAKE_BINARY_DIR}/formula-drum-mix2.png)
    set_tests_properties(formula_drum_vst3_editor_mix2 PROPERTIES ENVIRONMENT "GF_DRAWER_PAGE=5;FD_MIX_PAGE=1;GF_PLAY=1;GF_PARAMS=Play=1")
    add_test(NAME formula_drum_vst3_editor_ext COMMAND gf_vst3_snapshot $<TARGET_BUNDLE_DIR:formula-drum-vst3>
        ${CMAKE_BINARY_DIR}/formula-drum-ext.png)
    set_tests_properties(formula_drum_vst3_editor_ext PROPERTIES ENVIRONMENT "FD_TRACK=17;FD_PATTERN_MODE=1;GF_PLAY=1;GF_PARAMS=Play=1")
    add_test(NAME formula_drum_vst3_editor_throws COMMAND gf_vst3_snapshot $<TARGET_BUNDLE_DIR:formula-drum-vst3>
        ${CMAKE_BINARY_DIR}/formula-drum-throws.png)
    set_tests_properties(formula_drum_vst3_editor_throws PROPERTIES ENVIRONMENT "FD_DEMO_THROWS=1")
endif()
