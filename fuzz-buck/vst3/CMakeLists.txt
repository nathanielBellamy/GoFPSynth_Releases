# Fuzz Buck VST3 instrument (plan S5).
#
#   cmake --preset vst3-debug && cmake --build --preset vst3-debug && ctest --preset vst3-debug
#
# Builds fuzz-buck.vst3, validates it, links it into ~/Library/Audio/Plug-Ins/VST3/; ctest runs
# the unit tests, an end-to-end smoke host and editor snapshots (build/vst3-debug/fuzz-buck-*.png).
gf_add_synth_vst3(fuzz-buck-vst3
    NAME "fuzz-buck"
    ID "dev.gofpsynth.fuzz-buck.vst3"
    SOURCES fb_vst3.cpp
    RESOURCES ${CMAKE_CURRENT_SOURCE_DIR}/resource/fuzz-buck-logo.png
    LIBS fb_core
)

add_dependencies(gf_vst3_smoke fuzz-buck-vst3)
add_test(NAME vst3_smoke COMMAND gf_vst3_smoke $<TARGET_BUNDLE_DIR:fuzz-buck-vst3>)
if(APPLE)
    add_dependencies(gf_vst3_snapshot fuzz-buck-vst3)
    add_test(NAME vst3_editor COMMAND gf_vst3_snapshot $<TARGET_BUNDLE_DIR:fuzz-buck-vst3>
        ${CMAKE_BINARY_DIR}/fuzz-buck-editor.png)
    set_tests_properties(vst3_editor PROPERTIES ENVIRONMENT "GF_PARAMS=Part 2 Nudge=0.4") # a 20 ms flam on Part 2
    # every drawer page, with a note playing (meters, scope, LCD)
    foreach(page 0 1 2 3 4 5 6 7 8 9)
        add_test(NAME vst3_editor_page${page} COMMAND gf_vst3_snapshot $<TARGET_BUNDLE_DIR:fuzz-buck-vst3>
            ${CMAKE_BINARY_DIR}/fuzz-buck-page${page}.png)
        set_tests_properties(vst3_editor_page${page} PROPERTIES ENVIRONMENT "GF_DRAWER_PAGE=${page};GF_PLAY=1")
    endforeach()
endif()
