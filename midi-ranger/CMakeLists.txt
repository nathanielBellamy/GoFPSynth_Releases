cmake_minimum_required(VERSION 3.20)
project(midi-ranger VERSION 1.0.1 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON) # gnu11
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# ---------------------------------------------------------------------------
# Portable core: MIDI parsing, processing, routing. No hardware code here.
# ---------------------------------------------------------------------------
add_library(mr_core STATIC
    src/core/midi.c
    src/core/midi_parser.c
    src/core/chord.c
    src/core/transport.c
    src/core/settings.c
    src/core/params.c
    src/core/app.c
    src/core/mr_scenes.c
    src/core/mr_song.c
)
target_include_directories(mr_core PUBLIC src/core)
target_compile_options(mr_core PRIVATE -Wall -Wextra -Wshadow -Wconversion -Wno-sign-conversion)

if(CMAKE_SYSTEM_PROCESSOR STREQUAL "arm")
    # -----------------------------------------------------------------------
    # Firmware for the NUCLEO-H753ZI (STM32H753, Cortex-M7)
    # -----------------------------------------------------------------------
    enable_language(ASM)

    set(CMSIS_DEVICE_DIR ${CMAKE_SOURCE_DIR}/third_party/cmsis_device_h7)
    set(CMSIS_CORE_DIR ${CMAKE_SOURCE_DIR}/third_party/cmsis_core)
    if(NOT EXISTS ${CMSIS_DEVICE_DIR}/Include/stm32h7xx.h OR NOT EXISTS ${CMSIS_CORE_DIR})
        message(FATAL_ERROR "CMSIS submodules missing. Run: git submodule update --init")
    endif()
    find_path(CMSIS_CORE_INCLUDE core_cm7.h
        PATHS ${CMSIS_CORE_DIR}/Include ${CMSIS_CORE_DIR}/Core/Include ${CMSIS_CORE_DIR}/CMSIS/Core/Include
        NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH REQUIRED)

    # Device headers + ST's startup and SystemInit, compiled without our warnings.
    add_library(stm32h7_device OBJECT
        ${CMSIS_DEVICE_DIR}/Source/Templates/gcc/startup_stm32h753xx.s
        ${CMSIS_DEVICE_DIR}/Source/Templates/system_stm32h7xx.c
    )
    target_include_directories(stm32h7_device SYSTEM PUBLIC ${CMSIS_DEVICE_DIR}/Include ${CMSIS_CORE_INCLUDE})
    target_compile_definitions(stm32h7_device PUBLIC STM32H753xx HSE_VALUE=8000000UL)

    set(MR_LD ${CMAKE_SOURCE_DIR}/src/platform/stm32h7/stm32h753.ld)
    add_executable(midi-ranger
        src/platform/stm32h7/main.c
        src/platform/stm32h7/clock.c
        src/platform/stm32h7/uart.c
    )
    set_target_properties(midi-ranger PROPERTIES SUFFIX ".elf" LINK_DEPENDS ${MR_LD})
    target_link_libraries(midi-ranger PRIVATE mr_core stm32h7_device)
    # stm32-vcp preset: port 0 (the IN) reads the ST-LINK VCP instead of the DIN IN on PD6,
    # so the Mac plays into the engine (tools/midi_term.py --serial). plan/01 stage B.
    option(MR_STM32_VCP_IN "Port 0 reads the ST-LINK VCP instead of the DIN MIDI IN" OFF)
    if(MR_STM32_VCP_IN)
        target_compile_definitions(midi-ranger PRIVATE MR_STM32_VCP_IN=1)
    endif()
    target_include_directories(midi-ranger PRIVATE src/platform/stm32h7)
    target_compile_options(midi-ranger PRIVATE -Wall -Wextra -Wshadow)
    target_link_options(midi-ranger PRIVATE -T${MR_LD} -Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/midi-ranger.map)

    set(ELF ${CMAKE_CURRENT_BINARY_DIR}/midi-ranger.elf)
    set(BIN ${CMAKE_CURRENT_BINARY_DIR}/midi-ranger.bin)
    add_custom_command(TARGET midi-ranger POST_BUILD
        COMMAND ${ARM_OBJCOPY} -O binary ${ELF} ${BIN}
        COMMAND ${ARM_SIZE} ${ELF}
        BYPRODUCTS ${BIN}
        COMMENT "Creating midi-ranger.bin"
    )

    set(MR_OPENOCD_CFG ${CMAKE_SOURCE_DIR}/tools/openocd-nucleo-h753zi.cfg)
    # cmake --build --preset stm32-release --target flash
    add_custom_target(flash
        COMMAND ${OPENOCD} -f ${MR_OPENOCD_CFG} -c "program ${ELF} verify reset exit"
        DEPENDS midi-ranger USES_TERMINAL
        COMMENT "Flashing NUCLEO-H753ZI over ST-LINK"
    )
    # cmake --build --preset stm32-debug --target gdbserver   (gdb: target extended-remote :3333)
    add_custom_target(gdbserver
        COMMAND ${OPENOCD} -f ${MR_OPENOCD_CFG}
        DEPENDS midi-ranger USES_TERMINAL
    )
else()
    # -----------------------------------------------------------------------
    # Host: unit tests for the portable core, and the plugin builds
    # -----------------------------------------------------------------------
    option(MR_SANITIZE "Build the core and tests with ASan/UBSan" ON)
    option(MR_BUILD_VST3 "Build the VST3 plugin (needs third_party/vst3sdk)" OFF)

    # Plugin adapter: runs the core inside host audio blocks (plain C, no SDK).
    add_library(mr_plugin STATIC src/platform/plugin/mr_plugin.c src/platform/plugin/mr_scene_plugin.c)
    target_include_directories(mr_plugin PUBLIC src/platform/plugin)
    target_link_libraries(mr_plugin PUBLIC mr_core)
    target_compile_options(mr_plugin PRIVATE -Wall -Wextra -Wshadow -Wconversion -Wno-sign-conversion)

    # The control panel (M16): pages, encoders, view model. Shared by the STM32 box,
    # the FM-1 and the VST3 "Panel" view.
    add_library(mr_ui STATIC src/ui/panel.c)
    target_include_directories(mr_ui PUBLIC src/ui)
    target_link_libraries(mr_ui PUBLIC mr_core)
    target_compile_options(mr_ui PRIVATE -Wall -Wextra -Wshadow -Wconversion -Wno-sign-conversion)

    # The FM-1 build compiles all of these as ONE unit (stage.sh, unity.inc: flash budget,
    # plan/03), so their static names must not clash. This builds them that way here too.
    set(MR_UNITY_SOURCES ${CMAKE_SOURCE_DIR}/src/core/app.c ${CMAKE_SOURCE_DIR}/src/core/chord.c
        ${CMAKE_SOURCE_DIR}/src/core/midi.c ${CMAKE_SOURCE_DIR}/src/core/midi_parser.c
        ${CMAKE_SOURCE_DIR}/src/core/params.c ${CMAKE_SOURCE_DIR}/src/core/settings.c
        ${CMAKE_SOURCE_DIR}/src/core/transport.c ${CMAKE_SOURCE_DIR}/src/core/mr_song.c
        ${CMAKE_SOURCE_DIR}/src/ui/panel.c
        ${CMAKE_SOURCE_DIR}/src/platform/fm1/mr_fm1.c)
    set(MR_UNITY_C "/* Generated by CMake: every source the FM-1 build compiles as one unit. */\n")
    foreach(c ${MR_UNITY_SOURCES})
        string(APPEND MR_UNITY_C "#include \"${c}\"\n")
    endforeach()
    file(CONFIGURE OUTPUT ${CMAKE_BINARY_DIR}/mr_unity_check.c CONTENT "${MR_UNITY_C}")
    add_library(mr_unity_check OBJECT ${CMAKE_BINARY_DIR}/mr_unity_check.c)
    target_include_directories(mr_unity_check PRIVATE src/core src/ui src/platform/fm1)
    target_compile_definitions(mr_unity_check PRIVATE MR_PARAM_NO_LONG_NAMES=1 MR_PARAM_NO_KEYS=1 MR_FM1_NO_PANEL_PAGES=1 MR_NO_RECORDING=1 MR_PARAMS_PANEL_ONLY=1 MR_NO_SCENES=1
        MR_NO_PART_PATTERNS=1 APP_MAX_INPUTS=1 MR_SONG_MAX_PATTERNS=8u) # like stage.sh

    # M-VAVE FM-1 adapter (plan/03): the core as conductor of the FM-1's 8 tracks.
    # Host-tested here; the firmware build compiles it with FM1 Open's toolchain.
    add_library(mr_fm1 STATIC src/platform/fm1/mr_fm1.c)
    target_include_directories(mr_fm1 PUBLIC src/platform/fm1)
    target_link_libraries(mr_fm1 PUBLIC mr_core)
    target_compile_options(mr_fm1 PRIVATE -Wall -Wextra -Wshadow -Wconversion -Wno-sign-conversion)
    # Linked into a shared library (the .vst3 bundle).
    set_target_properties(mr_core mr_plugin mr_ui PROPERTIES POSITION_INDEPENDENT_CODE ON)

    enable_testing()
    add_executable(mr_tests
        test/test_main.c
        test/test_parser.c
        test/test_voicing.c
        test/test_chord.c
        test/test_router.c
        test/test_plugin.c
        test/test_transport.c
        test/test_arp.c
        test/test_ensemble.c
        test/test_echo.c
        test/test_detect.c
        test/test_feel.c
        test/test_clock.c
        test/test_settings.c
        test/test_params.c
        test/test_chance.c
        test/test_vintage.c
        test/test_pattern.c
        test/test_fm1.c
        test/test_ui.c
        test/test_dests.c
        test/test_scenes.c
        test/test_song.c
        test/fake_hal.c
    )
    target_link_libraries(mr_tests PRIVATE mr_plugin mr_fm1 mr_ui) # brings mr_core
    target_include_directories(mr_tests PRIVATE test)
    target_compile_options(mr_tests PRIVATE -Wall -Wextra)
    if(MR_SANITIZE AND NOT MSVC)
        foreach(t mr_core mr_plugin mr_fm1 mr_ui mr_tests)
            target_compile_options(${t} PRIVATE -fsanitize=address,undefined)
        endforeach()
        target_link_options(mr_tests PRIVATE -fsanitize=address,undefined)
    endif()
    add_test(NAME core COMMAND mr_tests)

    # The FM-1 UI (plan/03 U3a) with the real glue, adapter, panel and core on a fake FM1
    # Open: needs the FM1 Open headers (third_party/fm1_open submodule). Its sources
    # include ours as "midi_ranger/x.h", the way they sit in the FM1 Open tree (stage.sh).
    set(FM1_OPEN_DIR ${CMAKE_SOURCE_DIR}/third_party/fm1_open)
    if(EXISTS ${FM1_OPEN_DIR}/app/instrument.h)
        set(MR_FM1_INC ${CMAKE_BINARY_DIR}/fm1_inc)
        file(MAKE_DIRECTORY ${MR_FM1_INC}/midi_ranger)
        file(GLOB MR_FM1_HEADERS src/core/*.h src/ui/*.h src/platform/fm1/*.h src/platform/fm1/glue/*.h)
        foreach(h ${MR_FM1_HEADERS})
            get_filename_component(n ${h} NAME)
            file(CREATE_LINK ${h} ${MR_FM1_INC}/midi_ranger/${n} SYMBOLIC)
        endforeach()
        add_executable(mr_fm1_ui_tests
            test/test_fm1_ui.c
            test/fake_fm1_open.c
            src/platform/fm1/ui/fm1_ui.c
            src/platform/fm1/glue/mr_fm1_glue.c
            ${MR_UNITY_SOURCES} # core + panel + adapter, configured like the FM-1 build (below)
        )
        target_include_directories(mr_fm1_ui_tests PRIVATE test ${MR_FM1_INC} src/platform/fm1 src/platform/fm1/glue
            ${FM1_OPEN_DIR}/app ${FM1_OPEN_DIR}/app/synth ${FM1_OPEN_DIR}/sdk/include)
        target_include_directories(mr_fm1_ui_tests PRIVATE src/core src/ui)
        # The FM-1 build's switches (stage.sh): the UI is tested in the configuration it ships in.
        target_compile_definitions(mr_fm1_ui_tests PRIVATE FM1_HOST_TEST MR_TEST_OUT_DIR="${CMAKE_BINARY_DIR}"
            MR_PARAM_NO_LONG_NAMES=1 MR_NO_RECORDING=1 MR_PARAMS_PANEL_ONLY=1 MR_NO_SCENES=1
            MR_NO_PART_PATTERNS=1 APP_MAX_INPUTS=1 MR_SONG_MAX_PATTERNS=8u)
        target_compile_options(mr_fm1_ui_tests PRIVATE -Wall -Wextra)
        if(MR_SANITIZE AND NOT MSVC)
            target_compile_options(mr_fm1_ui_tests PRIVATE -fsanitize=address,undefined)
            target_link_options(mr_fm1_ui_tests PRIVATE -fsanitize=address,undefined)
        endif()
        add_test(NAME fm1_ui COMMAND mr_fm1_ui_tests)
    else()
        message(STATUS "third_party/fm1_open missing: no FM-1 UI tests (git submodule update --init third_party/fm1_open)")
    endif()

    # The parameter table as JSON (scripts look IDs up by key; the VST3 build
    # generates its editor layout from it).
    add_executable(mr_params_json tools/params_json.c)
    target_link_libraries(mr_params_json PRIVATE mr_core)
    if(MR_SANITIZE AND NOT MSVC)
        target_link_options(mr_params_json PRIVATE -fsanitize=address,undefined)
    endif()

    if(MR_BUILD_VST3)
        # Languages must be enabled at the top level. OBJCXX: the smoke-test
        # host loads bundles through the SDK's module_mac.mm.
        enable_language(CXX)
        if(APPLE)
            enable_language(OBJCXX)
        endif()
        add_subdirectory(src/platform/vst3)
    endif()
endif()
