# Gnomerheim (plan S7) as a VST3 instrument: the family shell + its own editor
# (gnomerheim/images/gnomerheim_vst3_gui_reference.JPG). ctest: smoke host, editor snapshots
# (build/vst3-debug/gnomerheim-editor.png, gnomerheim-page0..7.png, one per drawer page, a chord playing).
gf_add_synth_vst3(gnomerheim-vst3
    NAME "gnomerheim"
    ID "dev.gofpsynth.gnomerheim.vst3"
    SOURCES gn_vst3.cpp
    RESOURCES ${CMAKE_CURRENT_SOURCE_DIR}/resource/gnomerheim-logo.png
    LIBS gn_core
)
add_dependencies(gf_vst3_smoke gnomerheim-vst3)
add_test(NAME gnomerheim_vst3_smoke COMMAND gf_vst3_smoke $<TARGET_BUNDLE_DIR:gnomerheim-vst3>)
if(APPLE)
    add_dependencies(gf_vst3_snapshot gnomerheim-vst3)
    add_test(NAME gnomerheim_vst3_editor COMMAND gf_vst3_snapshot $<TARGET_BUNDLE_DIR:gnomerheim-vst3>
        ${CMAKE_BINARY_DIR}/gnomerheim-editor.png)
    set_tests_properties(gnomerheim_vst3_editor PROPERTIES ENVIRONMENT "GF_PLAY=1;GF_PARAMS=Part 2 Nudge=0.4") # a 20 ms flam on Part 2
    foreach(page 0 1 2 3 4 5 6 7)
        add_test(NAME gnomerheim_vst3_editor_page${page} COMMAND gf_vst3_snapshot $<TARGET_BUNDLE_DIR:gnomerheim-vst3>
            ${CMAKE_BINARY_DIR}/gnomerheim-page${page}.png)
        set_tests_properties(gnomerheim_vst3_editor_page${page} PROPERTIES ENVIRONMENT "GF_DRAWER_PAGE=${page};GF_PLAY=1")
    endforeach()
endif()
