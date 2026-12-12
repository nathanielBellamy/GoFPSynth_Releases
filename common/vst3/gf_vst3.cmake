# gf_vst3.cmake - The VST3 SDK (midi-ranger's submodule) and the family's shared VST3 code.
#
# A synth adds its bundle with gf_add_synth_vst3() (fuzz-buck/vst3/CMakeLists.txt). Building
# validates it with Steinberg's validator and links it into ~/Library/Audio/Plug-Ins/VST3/.

set(GF_VST3_SDK_DIR ${CMAKE_SOURCE_DIR}/midi-ranger/third_party/vst3sdk)
if(NOT EXISTS ${GF_VST3_SDK_DIR}/pluginterfaces/vst/vsttypes.h)
    message(FATAL_ERROR "VST3 SDK missing. Run: git -C midi-ranger submodule update --init third_party/vst3sdk && "
        "git -C midi-ranger/third_party/vst3sdk submodule update --init base cmake pluginterfaces public.sdk vstgui4")
endif()

set(SMTG_ENABLE_VST3_PLUGIN_EXAMPLES OFF)
set(SMTG_ENABLE_VST3_HOSTING_EXAMPLES OFF)
set(SMTG_ENABLE_VSTGUI_SUPPORT ON)
set(SMTG_BUILD_UNIVERSAL_BINARY OFF)
set(SMTG_RUN_VST_VALIDATOR ON)
option(SMTG_CREATE_PLUGIN_LINK "Link built plug-ins into the user VST3 directory" ON)
add_subdirectory(${GF_VST3_SDK_DIR} ${CMAKE_BINARY_DIR}/vst3sdk EXCLUDE_FROM_ALL)

# The SDK sets these in its own scope; smtg_add_vst3plugin needs them for the bundle entry.
set(SDK_ROOT ${GF_VST3_SDK_DIR})
set(public_sdk_SOURCE_DIR ${GF_VST3_SDK_DIR}/public.sdk)
set(pluginterfaces_SOURCE_DIR ${GF_VST3_SDK_DIR}/pluginterfaces)

set(GF_VST3_DIR ${CMAKE_SOURCE_DIR}/common/vst3)
set(GF_VST3_SOURCES
    ${GF_VST3_DIR}/gf_plugin.cpp
    ${GF_VST3_DIR}/gf_editor.cpp
    ${GF_VST3_DIR}/gf_pages.cpp
    ${GF_VST3_DIR}/gf_draw.cpp
    ${GF_VST3_DIR}/gf_generic_editor.cpp
    ${GF_VST3_SDK_DIR}/public.sdk/source/vst/vstsinglecomponenteffect.cpp
)

# gf_add_synth_vst3(<target> NAME <bundle name> SOURCES <...> RESOURCES <...> LIBS <...> ID <bundle id>)
function(gf_add_synth_vst3 target)
    cmake_parse_arguments(A "" "NAME;ID" "SOURCES;RESOURCES;LIBS" ${ARGN})
    smtg_add_vst3plugin(${target} PACKAGE_NAME "${A_NAME}" SOURCES_LIST ${A_SOURCES} ${GF_VST3_SOURCES})
    target_compile_definitions(${target} PRIVATE GF_VERSION_STR="${PROJECT_VERSION}")
    target_compile_features(${target} PRIVATE cxx_std_17)
    target_include_directories(${target} PRIVATE ${GF_VST3_SDK_DIR} ${GF_VST3_DIR})
    target_link_libraries(${target} PRIVATE sdk vstgui_support gf_host mr_ui ${A_LIBS})
    if(A_RESOURCES)
        smtg_target_add_plugin_resources(${target} RESOURCES ${A_RESOURCES})
    endif()
    if(SMTG_MAC)
        smtg_target_set_bundle(${target} BUNDLE_IDENTIFIER "${A_ID}" COMPANY_NAME "GoFPSynth")
    endif()
endfunction()

# Test hosts, shared by every synth: an end-to-end smoke host and an editor snapshot.
add_executable(gf_vst3_smoke
    ${GF_VST3_DIR}/smoke_host.cpp
    ${GF_VST3_SDK_DIR}/public.sdk/source/common/memorystream.cpp
    ${GF_VST3_SDK_DIR}/public.sdk/source/vst/hosting/plugprovider.cpp
)
if(APPLE)
    target_sources(gf_vst3_smoke PRIVATE ${GF_VST3_SDK_DIR}/public.sdk/source/vst/hosting/module_mac.mm)
    set_source_files_properties(${GF_VST3_SDK_DIR}/public.sdk/source/vst/hosting/module_mac.mm
        PROPERTIES COMPILE_FLAGS "-fobjc-arc")
    find_library(COCOA_FRAMEWORK Cocoa)
    target_link_libraries(gf_vst3_smoke PRIVATE ${COCOA_FRAMEWORK})
endif()
target_compile_features(gf_vst3_smoke PRIVATE cxx_std_17)
target_include_directories(gf_vst3_smoke PRIVATE ${GF_VST3_SDK_DIR})
target_link_libraries(gf_vst3_smoke PRIVATE sdk_hosting gf_core gf_host)

if(APPLE)
    add_executable(gf_vst3_snapshot
        ${GF_VST3_DIR}/editor_snapshot.mm
        ${GF_VST3_SDK_DIR}/public.sdk/source/common/memorystream.cpp
        ${GF_VST3_SDK_DIR}/public.sdk/source/vst/hosting/plugprovider.cpp
        ${GF_VST3_SDK_DIR}/public.sdk/source/vst/hosting/module_mac.mm
    )
    set_source_files_properties(${GF_VST3_DIR}/editor_snapshot.mm PROPERTIES COMPILE_FLAGS "-fobjc-arc")
    target_compile_features(gf_vst3_snapshot PRIVATE cxx_std_17)
    target_include_directories(gf_vst3_snapshot PRIVATE ${GF_VST3_SDK_DIR})
    target_link_libraries(gf_vst3_snapshot PRIVATE sdk_hosting gf_core gf_host ${COCOA_FRAMEWORK})
endif()
