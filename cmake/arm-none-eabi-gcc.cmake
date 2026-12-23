# Arm GCC for the STM32U5A5 (Cortex-M33 with FPU and DSP instructions).
#
# Looks on PATH, then in ~/.local/opt/arm-gcc. For anywhere else configure with
# -DARM_GCC_DIR=/path/to/toolchain/bin
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR ARM)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES ARM_GCC_DIR)

find_program(ARM_GCC arm-none-eabi-gcc
    HINTS ${ARM_GCC_DIR}
    PATHS "$ENV{HOME}/.local/opt/arm-gcc/bin"
    REQUIRED)
get_filename_component(ARM_GCC_BIN "${ARM_GCC}" DIRECTORY)

set(CMAKE_C_COMPILER   "${ARM_GCC}")
set(CMAKE_CXX_COMPILER "${ARM_GCC_BIN}/arm-none-eabi-g++")
set(CMAKE_ASM_COMPILER "${ARM_GCC}")
set(CMAKE_AR           "${ARM_GCC_BIN}/arm-none-eabi-ar")
set(CMAKE_RANLIB       "${ARM_GCC_BIN}/arm-none-eabi-ranlib")
set(CMAKE_OBJCOPY      "${ARM_GCC_BIN}/arm-none-eabi-objcopy")
set(CMAKE_SIZE_TOOL    "${ARM_GCC_BIN}/arm-none-eabi-size")

set(CPU_FLAGS "-mcpu=cortex-m33 -mthumb -mfpu=fpv5-sp-d16 -mfloat-abi=hard")
set(CMAKE_C_FLAGS_INIT   "${CPU_FLAGS} --specs=nano.specs -ffunction-sections -fdata-sections")
# Nothing here needs what costs memory in C++.
set(CMAKE_CXX_FLAGS_INIT "${CMAKE_C_FLAGS_INIT} -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-unwind-tables -fno-asynchronous-unwind-tables")
set(CMAKE_ASM_FLAGS_INIT "${CPU_FLAGS} -x assembler-with-cpp")
# CMake passes the C flags when linking too.
set(CMAKE_EXE_LINKER_FLAGS_INIT "-Wl,--gc-sections")

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
