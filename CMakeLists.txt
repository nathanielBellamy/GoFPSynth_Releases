cmake_minimum_required(VERSION 3.20)
project(GoFPSynth VERSION 1.0.1 LANGUAGES C)

# GoFPSynth (Garden of Forking Paths): a family of synths sharing one core, platform layers
# and tooling, with midi-ranger (submodule) as every synth's arpeggiator. See README.md.

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON) # gnu11, like midi-ranger
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(common/cmake/midi_ranger.cmake)

set(GF_WARNINGS -Wall -Wextra -Wshadow -Wno-sign-conversion)
# DSP is always optimized, even in Debug: a -O0 supersaw can't keep up in a DAW.
set(GF_DSP_OPT -O2 -fno-math-errno)

# ---------------------------------------------------------------------------------------------
# The family core: param tables, presets, DSP helpers. Portable C11, no malloc, no hardware.
# ---------------------------------------------------------------------------------------------
add_library(gf_core STATIC
    common/core/gf_params.c
    common/core/gf_preset.c
    common/core/gf_midi.c
    common/core/gf_nudge.c
    common/core/gf_mod.c
    common/core/gf_host_params.c
    common/core/gf_seq.c
)
target_include_directories(gf_core PUBLIC common/core)
target_link_libraries(gf_core PUBLIC mr_core) # strbuf.h, settings.h (presets embed midi-ranger's)
target_compile_options(gf_core PRIVATE ${GF_WARNINGS})

# Fuzz Buck: the supersaw engine, its params and factory patches.
add_library(fb_core STATIC
    fuzz-buck/core/fb_engine.c
    fuzz-buck/core/fb_params.c
    fuzz-buck/core/fb_patches.c
    fuzz-buck/core/fb_keymap.c
)
target_include_directories(fb_core PUBLIC fuzz-buck/core)
target_link_libraries(fb_core PUBLIC gf_core)
target_compile_options(fb_core PRIVATE ${GF_WARNINGS} -Wdouble-promotion ${GF_DSP_OPT}) # float only: the M7 FPU
target_link_libraries(fb_core PUBLIC m)

# The second family member (plan S7): Gnomerheim, an Oberheim-style poly.
add_library(gn_core STATIC
    gnomerheim/core/gn_engine.c
    gnomerheim/core/gn_params.c
)
target_include_directories(gn_core PUBLIC gnomerheim/core)
target_link_libraries(gn_core PUBLIC gf_core m)
target_compile_options(gn_core PRIVATE ${GF_WARNINGS} -Wdouble-promotion ${GF_DSP_OPT})

# The third member (formula-drum/plan.md): Formula Drum, a drum synth + sequencer.
add_library(fd_core STATIC
    formula-drum/core/fd_engine.c
    formula-drum/core/fd_voice.c
    formula-drum/core/fd_fx.c
    formula-drum/core/fd_params.c
    formula-drum/core/fd_kits.c
)
target_include_directories(fd_core PUBLIC formula-drum/core)
target_link_libraries(fd_core PUBLIC gf_core m)
target_compile_options(fd_core PRIVATE ${GF_WARNINGS} -Wdouble-promotion ${GF_DSP_OPT})

if(CMAKE_SYSTEM_PROCESSOR STREQUAL "arm")
    # -----------------------------------------------------------------------------------------
    # Fuzz Buck firmware for the NUCLEO-H753ZI (plan S6): midi-ranger + the synth + SAI audio.
    # midi-ranger's board code (clocks, UARTs, linker script) is used as it is.
    #   cmake --preset stm32-release && cmake --build --preset stm32-release [--target flash]
    # -----------------------------------------------------------------------------------------
    enable_language(ASM)
    # The boards (user, 2026-11-24): 2 parts x 4 binaural voices = 16 chains, the H753's ceiling
    # (fuzz-buck/plan.md, Budget). The desktop default is 256 (128 binaural).
    target_compile_definitions(fb_core PUBLIC FB_MAX_SR=48000 FB_CHAINS=16 FB_PART_CHAINS=8 FB_MAX_PARTS=2)
    set(CMSIS_DEVICE_DIR ${MR_DIR}/third_party/cmsis_device_h7)
    set(CMSIS_CORE_DIR ${MR_DIR}/third_party/cmsis_core)
    if(NOT EXISTS ${CMSIS_DEVICE_DIR}/Include/stm32h7xx.h OR NOT EXISTS ${CMSIS_CORE_DIR})
        message(FATAL_ERROR "CMSIS submodules missing: git -C midi-ranger submodule update --init --depth 1 "
            "third_party/cmsis_device_h7 third_party/cmsis_core")
    endif()
    find_path(CMSIS_CORE_INCLUDE core_cm7.h
        PATHS ${CMSIS_CORE_DIR}/Include ${CMSIS_CORE_DIR}/Core/Include ${CMSIS_CORE_DIR}/CMSIS/Core/Include
        NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH REQUIRED)
    add_library(stm32h7_device OBJECT
        ${CMSIS_DEVICE_DIR}/Source/Templates/gcc/startup_stm32h753xx.s
        ${CMSIS_DEVICE_DIR}/Source/Templates/system_stm32h7xx.c
    )
    target_include_directories(stm32h7_device SYSTEM PUBLIC ${CMSIS_DEVICE_DIR}/Include ${CMSIS_CORE_INCLUDE})
    target_compile_definitions(stm32h7_device PUBLIC STM32H753xx HSE_VALUE=8000000UL)

    set(MR_STM32 ${MR_SRC}/platform/stm32h7)
    set(FB_LD ${MR_STM32}/stm32h753.ld)
    add_executable(fuzz-buck
        fuzz-buck/stm32/main.c
        fuzz-buck/stm32/audio.c
        fuzz-buck/stm32/fb_board.c
        ${MR_STM32}/clock.c
        ${MR_STM32}/uart.c
    )
    set_target_properties(fuzz-buck PROPERTIES SUFFIX ".elf" LINK_DEPENDS ${FB_LD})
    target_include_directories(fuzz-buck PRIVATE fuzz-buck/stm32 ${MR_STM32})
    target_link_libraries(fuzz-buck PRIVATE fb_core stm32h7_device)
    target_compile_options(fuzz-buck PRIVATE -Wall -Wextra -Wshadow)
    target_link_options(fuzz-buck PRIVATE -T${FB_LD} -Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/fuzz-buck.map)
    option(MR_STM32_VCP_IN "MIDI IN from the ST-LINK VCP instead of the DIN IN" OFF)
    if(MR_STM32_VCP_IN)
        target_compile_definitions(fuzz-buck PRIVATE MR_STM32_VCP_IN=1)
    endif()
    set(ELF ${CMAKE_CURRENT_BINARY_DIR}/fuzz-buck.elf)
    add_custom_command(TARGET fuzz-buck POST_BUILD
        COMMAND ${ARM_OBJCOPY} -O binary ${ELF} ${CMAKE_CURRENT_BINARY_DIR}/fuzz-buck.bin
        COMMAND ${ARM_SIZE} ${ELF}
        COMMENT "fuzz-buck.bin")
    set(FB_OPENOCD_CFG ${MR_DIR}/tools/openocd-nucleo-h753zi.cfg)
    add_custom_target(flash COMMAND ${OPENOCD} -f ${FB_OPENOCD_CFG} -c "program ${ELF} verify reset exit"
        DEPENDS fuzz-buck USES_TERMINAL COMMENT "Flashing NUCLEO-H753ZI")
    add_custom_target(gdbserver COMMAND ${OPENOCD} -f ${FB_OPENOCD_CFG} DEPENDS fuzz-buck USES_TERMINAL)
else()
    option(GF_SANITIZE "Build the cores and tests with ASan/UBSan" ON)
    option(GF_BUILD_VST3 "Build the VST3 plug-ins (needs midi-ranger/third_party/vst3sdk)" OFF)

    # The host adapter: engine + midi-ranger in host audio blocks (VST3, tests, tools).
    add_library(gf_host STATIC common/host/gf_host.c common/host/gf_scene_host.c)
    target_include_directories(gf_host PUBLIC common/host)
    target_link_libraries(gf_host PUBLIC gf_core mr_plugin)
    target_compile_options(gf_host PRIVATE ${GF_WARNINGS})
    set_target_properties(gf_core fb_core gn_core fd_core gf_host PROPERTIES POSITION_INDEPENDENT_CODE ON)

    enable_testing()
    add_executable(fb_tests
        common/test/test_main.c
        common/test/test_gf_params.c
        common/test/test_preset.c
        common/test/test_scene_host.c
        fuzz-buck/test/test_fb_params.c
        fuzz-buck/test/test_engine.c
        fuzz-buck/test/test_voices.c
        fuzz-buck/test/test_sound.c
        fuzz-buck/test/test_host.c
        fuzz-buck/test/test_keymap.c
        fuzz-buck/test/test_board.c
        common/test/test_conformance.c
        gnomerheim/test/test_gn_params.c
        gnomerheim/test/test_gnomerheim.c
        common/test/test_seq.c
        common/test/test_mod.c
        formula-drum/test/test_fd_params.c
        formula-drum/test/test_formula_drum.c
        fuzz-buck/test/fb_test_util.c
        fuzz-buck/stm32/fb_board.c
    )
    target_include_directories(fb_tests PRIVATE common/test common/tools fuzz-buck/test fuzz-buck/stm32)
    target_link_libraries(fb_tests PRIVATE fb_core gn_core fd_core gf_host)
    target_compile_options(fb_tests PRIVATE -Wall -Wextra)
    target_compile_definitions(fb_tests PRIVATE GF_TEST_OUT_DIR="${CMAKE_BINARY_DIR}")
    if(GF_SANITIZE AND NOT MSVC)
        foreach(t mr_core mr_plugin mr_ui gf_core fb_core gn_core fd_core gf_host fb_tests)
            target_compile_options(${t} PRIVATE -fsanitize=address,undefined)
        endforeach()
        target_link_options(fb_tests PRIVATE -fsanitize=address,undefined)
    endif()
    add_test(NAME fuzz_buck COMMAND fb_tests)

    # Offline renderer (S1): play a note list through a patch into a WAV.
    add_executable(fb_render fuzz-buck/tools/fb_render.c)
    target_include_directories(fb_render PRIVATE common/tools)
    target_link_libraries(fb_render PRIVATE fb_core gn_core fd_core gf_host)
    # CPU budget (plan "Budget"): chains x samples per second, on this machine.
    add_executable(fb_bench fuzz-buck/tools/fb_bench.c)
    target_link_libraries(fb_bench PRIVATE fb_core)
    if(GF_SANITIZE AND NOT MSVC)
        target_link_options(fb_render PRIVATE -fsanitize=address,undefined)
        target_link_options(fb_bench PRIVATE -fsanitize=address,undefined)
    endif()
    # The param tables as JSON, for scripts and the editor generator.
    add_executable(fb_params_json fuzz-buck/tools/fb_params_json.c)
    target_link_libraries(fb_params_json PRIVATE fb_core gf_host)
    if(GF_SANITIZE AND NOT MSVC)
        target_link_options(fb_params_json PRIVATE -fsanitize=address,undefined)
    endif()

    if(GF_BUILD_VST3)
        enable_language(CXX)
        if(APPLE)
            enable_language(OBJCXX) # the snapshot host loads bundles through module_mac.mm
        endif()
        include(common/vst3/gf_vst3.cmake)
        add_subdirectory(fuzz-buck/vst3)
        add_subdirectory(gnomerheim/vst3)
        add_subdirectory(formula-drum/vst3)
    endif()
endif()
