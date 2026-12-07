# CMake toolchain file: arm-none-eabi-gcc for the STM32H753 (Cortex-M7, NUCLEO-H753ZI).
#
#   cmake --preset stm32-debug        (see CMakePresets.json)
#
# Install the toolchain with `brew install --cask gcc-arm-embedded` (Arm GNU Toolchain,
# includes newlib-nano). The cask installs under /Applications/ArmGNUToolchain/<version>/.

set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR arm)
set(CMAKE_CROSSCOMPILING TRUE)

# Newest installed Arm GNU Toolchain first, then anything on the usual paths.
file(GLOB _arm_dirs LIST_DIRECTORIES true "/Applications/ArmGNUToolchain/*/arm-none-eabi/bin")
list(SORT _arm_dirs COMPARE NATURAL ORDER DESCENDING)
set(_hints ${_arm_dirs} /opt/homebrew/bin /usr/local/bin /usr/bin)
find_program(ARM_GCC arm-none-eabi-gcc HINTS ${_hints} REQUIRED)
get_filename_component(_arm_bin ${ARM_GCC} DIRECTORY)
find_program(ARM_OBJCOPY arm-none-eabi-objcopy HINTS ${_arm_bin} REQUIRED)
find_program(ARM_SIZE arm-none-eabi-size HINTS ${_arm_bin} REQUIRED)
find_program(ARM_GCC_AR arm-none-eabi-gcc-ar HINTS ${_arm_bin} REQUIRED)
find_program(ARM_GCC_RANLIB arm-none-eabi-gcc-ranlib HINTS ${_arm_bin} REQUIRED)
find_program(OPENOCD openocd HINTS /opt/homebrew/bin /usr/local/bin)

set(CMAKE_C_COMPILER ${ARM_GCC})
set(CMAKE_ASM_COMPILER ${ARM_GCC})
set(CMAKE_AR ${ARM_GCC_AR} CACHE FILEPATH "" FORCE)
set(CMAKE_RANLIB ${ARM_GCC_RANLIB} CACHE FILEPATH "" FORCE)
# Don't try to link a host-style test executable during compiler checks.
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

set(MR_CPU_FLAGS "-mcpu=cortex-m7 -mthumb -mfpu=fpv5-d16 -mfloat-abi=hard")
set(CMAKE_C_FLAGS_INIT "${MR_CPU_FLAGS} -ffunction-sections -fdata-sections")
set(CMAKE_ASM_FLAGS_INIT "${MR_CPU_FLAGS} -x assembler-with-cpp")
# nano.specs: newlib-nano (memset/memcpy). nosys.specs: stub syscalls; we never use stdio or malloc.
set(CMAKE_EXE_LINKER_FLAGS_INIT
    "${MR_CPU_FLAGS} -Wl,--gc-sections --specs=nano.specs --specs=nosys.specs -Wl,--print-memory-usage -Wl,--no-warn-rwx-segments")

# Debug info never goes to flash, so keep -g3 in release too (CLion can still step it).
set(CMAKE_C_FLAGS_DEBUG_INIT "-Og -g3")
set(CMAKE_C_FLAGS_RELEASE_INIT "-O2 -g3")
set(CMAKE_ASM_FLAGS_DEBUG_INIT "-g3")
set(CMAKE_ASM_FLAGS_RELEASE_INIT "-g3")

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
