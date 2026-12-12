# midi-ranger VST3 plugin (plan/02_vst3_plugin_testbed.md).
#
#   cmake --preset vst3-debug && cmake --build --preset vst3-debug
#
# Builds midi-ranger.vst3, runs Steinberg's validator on it, and symlinks it
# into ~/Library/Audio/Plug-Ins/VST3/ so Reaper finds it.

set(MR_VST3_SDK_DIR ${CMAKE_SOURCE_DIR}/third_party/vst3sdk)
if(NOT EXISTS ${MR_VST3_SDK_DIR}/pluginterfaces/vst/vsttypes.h)
    message(FATAL_ERROR "VST3 SDK missing. Run: git submodule update --init third_party/vst3sdk && "
        "git -C third_party/vst3sdk submodule update --init base cmake pluginterfaces public.sdk vstgui4")
endif()

# Only what we need from the SDK: libraries, VSTGUI (the editor) and the validator. No examples,
# native arch only (Reaper on Apple silicon runs arm64).
set(SMTG_ENABLE_VST3_PLUGIN_EXAMPLES OFF)
set(SMTG_ENABLE_VST3_HOSTING_EXAMPLES OFF)
set(SMTG_ENABLE_VSTGUI_SUPPORT ON)
set(SMTG_BUILD_UNIVERSAL_BINARY OFF)
set(SMTG_RUN_VST_VALIDATOR ON)
option(SMTG_CREATE_PLUGIN_LINK "Link built plug-ins into the user VST3 directory" ON)
add_subdirectory(${MR_VST3_SDK_DIR} ${CMAKE_BINARY_DIR}/vst3sdk EXCLUDE_FROM_ALL)

# The SDK sets these in its own directory scope only; smtg_add_vst3plugin needs
# them here to add the bundle entry point (macmain.cpp).
set(SDK_ROOT ${MR_VST3_SDK_DIR})
set(public_sdk_SOURCE_DIR ${MR_VST3_SDK_DIR}/public.sdk)
set(pluginterfaces_SOURCE_DIR ${MR_VST3_SDK_DIR}/pluginterfaces)

smtg_add_vst3plugin(midi-ranger-vst3
    PACKAGE_NAME "midi-ranger"
    SOURCES_LIST
        mr_vst3.cpp
        mr_theme.cpp
        ${MR_VST3_SDK_DIR}/public.sdk/source/vst/vstsinglecomponenteffect.cpp
)
target_compile_features(midi-ranger-vst3 PRIVATE cxx_std_17)
target_include_directories(midi-ranger-vst3 PRIVATE ${MR_VST3_SDK_DIR})
target_link_libraries(midi-ranger-vst3 PRIVATE sdk vstgui_support mr_plugin mr_ui)
# Editor layout: generated from the core's parameter table on every build that
# changes it (mr_params_json -> params.json -> gen_uidesc.py), never edited by hand.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(MR_PARAMS_JSON ${CMAKE_CURRENT_BINARY_DIR}/params.json)
set(MR_UIDESC ${CMAKE_CURRENT_BINARY_DIR}/resource/midi-ranger.uidesc)
add_custom_command(
    OUTPUT ${MR_UIDESC}
    COMMAND mr_params_json ${MR_PARAMS_JSON}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/resource
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/resource/gen_uidesc.py
            --params ${MR_PARAMS_JSON} --out ${MR_UIDESC}
    DEPENDS mr_params_json ${CMAKE_CURRENT_SOURCE_DIR}/resource/gen_uidesc.py
    COMMENT "Generating the editor layout from the parameter table"
    VERBATIM
)
# The logo, one bitmap per color theme (tools/gen_logo.py makes them from reference/).
smtg_target_add_plugin_resources(midi-ranger-vst3 RESOURCES ${MR_UIDESC}
    ${CMAKE_CURRENT_SOURCE_DIR}/resource/logo-amber.png ${CMAKE_CURRENT_SOURCE_DIR}/resource/logo-ice.png)

if(SMTG_MAC)
    smtg_target_set_bundle(midi-ranger-vst3
        BUNDLE_IDENTIFIER "dev.midi-ranger.vst3"
        COMPANY_NAME "midi-ranger"
    )
endif()

# End-to-end smoke test: load the built bundle like a host and play a chord.
add_executable(mr_vst3_smoke
    smoke_host.cpp
    ${MR_VST3_SDK_DIR}/public.sdk/source/common/memorystream.cpp
    ${MR_VST3_SDK_DIR}/public.sdk/source/vst/hosting/plugprovider.cpp
)
if(APPLE)
    target_sources(mr_vst3_smoke PRIVATE ${MR_VST3_SDK_DIR}/public.sdk/source/vst/hosting/module_mac.mm)
    set_source_files_properties(${MR_VST3_SDK_DIR}/public.sdk/source/vst/hosting/module_mac.mm
        PROPERTIES COMPILE_FLAGS "-fobjc-arc")
endif()
target_compile_features(mr_vst3_smoke PRIVATE cxx_std_17)
target_include_directories(mr_vst3_smoke PRIVATE ${MR_VST3_SDK_DIR})
target_link_libraries(mr_vst3_smoke PRIVATE sdk_hosting mr_core) # mr_core: params by key
if(APPLE)
    find_library(COCOA_FRAMEWORK Cocoa)
    target_link_libraries(mr_vst3_smoke PRIVATE ${COCOA_FRAMEWORK})
endif()
add_dependencies(mr_vst3_smoke midi-ranger-vst3)
add_test(NAME vst3_smoke COMMAND mr_vst3_smoke $<TARGET_BUNDLE_DIR:midi-ranger-vst3>)

if(APPLE)
    # Opens the editor like a host and saves a PNG of it (ctest vst3_editor).
    add_executable(mr_vst3_editor_snapshot
        editor_snapshot.mm
        ${MR_VST3_SDK_DIR}/public.sdk/source/common/memorystream.cpp
        ${MR_VST3_SDK_DIR}/public.sdk/source/vst/hosting/plugprovider.cpp
        ${MR_VST3_SDK_DIR}/public.sdk/source/vst/hosting/module_mac.mm
    )
    set_source_files_properties(editor_snapshot.mm PROPERTIES COMPILE_FLAGS "-fobjc-arc")
    target_compile_features(mr_vst3_editor_snapshot PRIVATE cxx_std_17)
    target_include_directories(mr_vst3_editor_snapshot PRIVATE ${MR_VST3_SDK_DIR})
    target_link_libraries(mr_vst3_editor_snapshot PRIVATE sdk_hosting mr_core ${COCOA_FRAMEWORK})
    add_dependencies(mr_vst3_editor_snapshot midi-ranger-vst3)
    add_test(NAME vst3_editor COMMAND mr_vst3_editor_snapshot
        $<TARGET_BUNDLE_DIR:midi-ranger-vst3> ${CMAKE_BINARY_DIR}/midi-ranger-editor.png)
    # The same, opened on the Panel view (M16) on its Rhythm page: midi-ranger-panel.png.
    add_test(NAME vst3_panel COMMAND mr_vst3_editor_snapshot
        $<TARGET_BUNDLE_DIR:midi-ranger-vst3> ${CMAKE_BINARY_DIR}/midi-ranger-panel.png)
    set_tests_properties(vst3_panel PROPERTIES ENVIRONMENT "MR_VST3_OPEN_PANEL=1;MR_VST3_PANEL_PAGE=1")
    # The Panel's Dest page (plan/04 D4) on the snapshot host's destinations (Part 2: 3 of them):
    # midi-ranger-panel-dest.png. (Page index 9 = "Dest" in src/ui/panel.c.)
    add_test(NAME vst3_panel_dest COMMAND mr_vst3_editor_snapshot
        $<TARGET_BUNDLE_DIR:midi-ranger-vst3> ${CMAKE_BINARY_DIR}/midi-ranger-panel-dest.png)
    set_tests_properties(vst3_panel_dest PROPERTIES ENVIRONMENT "MR_VST3_OPEN_PANEL=1;MR_VST3_PANEL_PAGE=10")
    # The second color theme (mr_theme.h; MR_VST3_THEME overrides the user's preference and
    # isn't saved): midi-ranger-editor-ice.png, midi-ranger-panel-ice.png.
    add_test(NAME vst3_editor_ice COMMAND mr_vst3_editor_snapshot
        $<TARGET_BUNDLE_DIR:midi-ranger-vst3> ${CMAKE_BINARY_DIR}/midi-ranger-editor-ice.png)
    set_tests_properties(vst3_editor_ice PROPERTIES ENVIRONMENT "MR_VST3_THEME=ice")
    add_test(NAME vst3_panel_ice COMMAND mr_vst3_editor_snapshot
        $<TARGET_BUNDLE_DIR:midi-ranger-vst3> ${CMAKE_BINARY_DIR}/midi-ranger-panel-ice.png)
    set_tests_properties(vst3_panel_ice PROPERTIES ENVIRONMENT "MR_VST3_THEME=ice;MR_VST3_OPEN_PANEL=1;MR_VST3_PANEL_PAGE=5")
    # Amber -> Ice while open: the view is rebuilt, and its per-part controls must be bound to
    # the selected part again (Part 2's values in midi-ranger-editor-switched.png).
    add_test(NAME vst3_theme_switch COMMAND mr_vst3_editor_snapshot
        $<TARGET_BUNDLE_DIR:midi-ranger-vst3> ${CMAKE_BINARY_DIR}/midi-ranger-editor-switched.png)
    set_tests_properties(vst3_theme_switch PROPERTIES ENVIRONMENT "MR_VST3_THEME=amber;MR_VST3_SWITCH_THEME=ice")
    # The Song editor (plan/05) open over the editor on a demo song: midi-ranger-song.png.
    add_test(NAME vst3_song COMMAND mr_vst3_editor_snapshot
        $<TARGET_BUNDLE_DIR:midi-ranger-vst3> ${CMAKE_BINARY_DIR}/midi-ranger-song.png)
    set_tests_properties(vst3_song PROPERTIES ENVIRONMENT "MR_VST3_OPEN_SONG=1")
endif()
