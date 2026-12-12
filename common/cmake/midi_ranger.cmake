# midi_ranger.cmake - midi-ranger's portable libraries, built from the submodule's sources.
#
# The family repo doesn't add_subdirectory() midi-ranger: its CMakeLists assumes it is the top
# level (CMAKE_SOURCE_DIR paths, its own tests and firmware). The libraries a synth links are
# defined here instead, from the same files, so the submodule stays untouched.
set(MR_DIR ${CMAKE_SOURCE_DIR}/midi-ranger)
set(MR_SRC ${MR_DIR}/src)
if(NOT EXISTS ${MR_SRC}/core/app.c)
    message(FATAL_ERROR "midi-ranger submodule missing. Run: git submodule update --init midi-ranger")
endif()

set(MR_WARNINGS -Wall -Wextra -Wshadow -Wconversion -Wno-sign-conversion)

add_library(mr_core STATIC
    ${MR_SRC}/core/midi.c
    ${MR_SRC}/core/midi_parser.c
    ${MR_SRC}/core/chord.c
    ${MR_SRC}/core/transport.c
    ${MR_SRC}/core/settings.c
    ${MR_SRC}/core/params.c
    ${MR_SRC}/core/app.c
    ${MR_SRC}/core/mr_scenes.c
    ${MR_SRC}/core/mr_song.c
)
target_include_directories(mr_core PUBLIC ${MR_SRC}/core)
target_compile_options(mr_core PRIVATE ${MR_WARNINGS})

if(NOT CMAKE_SYSTEM_PROCESSOR STREQUAL "arm")
    # The plug-in adapter (sample-accurate MIDI in host blocks) and the panel (M16).
    add_library(mr_plugin STATIC ${MR_SRC}/platform/plugin/mr_plugin.c ${MR_SRC}/platform/plugin/mr_scene_plugin.c)
    target_include_directories(mr_plugin PUBLIC ${MR_SRC}/platform/plugin)
    target_link_libraries(mr_plugin PUBLIC mr_core)
    target_compile_options(mr_plugin PRIVATE ${MR_WARNINGS})

    add_library(mr_ui STATIC ${MR_SRC}/ui/panel.c)
    target_include_directories(mr_ui PUBLIC ${MR_SRC}/ui)
    target_link_libraries(mr_ui PUBLIC mr_core)
    target_compile_options(mr_ui PRIVATE ${MR_WARNINGS})

    set_target_properties(mr_core mr_plugin mr_ui PROPERTIES POSITION_INDEPENDENT_CODE ON)
endif()
