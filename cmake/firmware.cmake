# Firmware image for the nuno-mini board (STM32U5A5ZJT6Q). Included by the main
# CMakeLists.txt when BUILD_SIM is OFF.
enable_language(ASM)

set(HAL_DIR      "${CMAKE_CURRENT_SOURCE_DIR}/external/stm32u5xx_hal_driver")
set(CMSIS_DIR    "${CMAKE_CURRENT_SOURCE_DIR}/external/cmsis_device_u5")
set(FREERTOS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/external/FreeRTOS")
set(FATFS_DIR    "${CMAKE_CURRENT_SOURCE_DIR}/external/fatfs/source")
set(TINYUSB_DIR  "${CMAKE_CURRENT_SOURCE_DIR}/external/tinyusb/src")
set(CONFIG_DIR   "${CMAKE_CURRENT_SOURCE_DIR}/src/platform/config")

foreach(_file "${HAL_DIR}/Inc/stm32u5xx_hal.h" "${CMSIS_DIR}/Include/stm32u5a5xx.h"
              "${CMAKE_CURRENT_SOURCE_DIR}/external/cmsis_core/CMSIS/Core/Include/core_cm33.h"
              "${FREERTOS_DIR}/tasks.c" "${FATFS_DIR}/ff.c" "${TINYUSB_DIR}/tusb.c")
  if(NOT EXISTS "${_file}")
    message(FATAL_ERROR "Missing ${_file}\nRun: git submodule update --init --depth 1 external/stm32u5xx_hal_driver external/cmsis_device_u5 external/cmsis_core external/FreeRTOS external/fatfs external/tinyusb")
  endif()
endforeach()

# --- Vendor code -------------------------------------------------------------

add_library(stm32u5 STATIC
    "${CMSIS_DIR}/Source/Templates/system_stm32u5xx.c"
    "${HAL_DIR}/Src/stm32u5xx_hal.c"
    "${HAL_DIR}/Src/stm32u5xx_hal_adc.c"
    "${HAL_DIR}/Src/stm32u5xx_hal_adc_ex.c"
    "${HAL_DIR}/Src/stm32u5xx_hal_cortex.c"
    "${HAL_DIR}/Src/stm32u5xx_hal_dma.c"
    "${HAL_DIR}/Src/stm32u5xx_hal_dma_ex.c"
    "${HAL_DIR}/Src/stm32u5xx_hal_flash.c"
    "${HAL_DIR}/Src/stm32u5xx_hal_flash_ex.c"
    "${HAL_DIR}/Src/stm32u5xx_hal_gpio.c"
    "${HAL_DIR}/Src/stm32u5xx_hal_i2c.c"
    "${HAL_DIR}/Src/stm32u5xx_hal_icache.c"
    "${HAL_DIR}/Src/stm32u5xx_hal_pwr.c"
    "${HAL_DIR}/Src/stm32u5xx_hal_pwr_ex.c"
    "${HAL_DIR}/Src/stm32u5xx_hal_rcc.c"
    "${HAL_DIR}/Src/stm32u5xx_hal_rcc_ex.c"
    "${HAL_DIR}/Src/stm32u5xx_hal_sai.c"
    "${HAL_DIR}/Src/stm32u5xx_hal_sd.c"
    "${HAL_DIR}/Src/stm32u5xx_hal_sd_ex.c"
    "${HAL_DIR}/Src/stm32u5xx_hal_spi.c"
    "${HAL_DIR}/Src/stm32u5xx_hal_spi_ex.c"
    "${HAL_DIR}/Src/stm32u5xx_ll_sdmmc.c"
)
target_include_directories(stm32u5 SYSTEM PUBLIC
    "${CONFIG_DIR}"
    "${HAL_DIR}/Inc"
    "${CMSIS_DIR}/Include"
    "${CMAKE_CURRENT_SOURCE_DIR}/external/cmsis_core/CMSIS/Core/Include"
)
target_compile_definitions(stm32u5 PUBLIC STM32U5A5xx USE_HAL_DRIVER)

# heap_3 allocates with malloc(), so tasks and decoders share all spare RAM.
add_library(freertos STATIC
    "${FREERTOS_DIR}/tasks.c"
    "${FREERTOS_DIR}/queue.c"
    "${FREERTOS_DIR}/list.c"
    "${FREERTOS_DIR}/portable/MemMang/heap_3.c"
    "${FREERTOS_DIR}/portable/GCC/ARM_CM33_NTZ/non_secure/port.c"
    "${FREERTOS_DIR}/portable/GCC/ARM_CM33_NTZ/non_secure/portasm.c"
)
target_include_directories(freertos SYSTEM PUBLIC
    "${CONFIG_DIR}"
    "${FREERTOS_DIR}/include"
    "${FREERTOS_DIR}/portable/GCC/ARM_CM33_NTZ/non_secure"
)

include("${CMAKE_CURRENT_SOURCE_DIR}/src/platform/fatfs/fatfs.cmake")
add_library(fatfs STATIC ${FATFS_SOURCES})
target_include_directories(fatfs SYSTEM PUBLIC "${CONFIG_DIR}" "${FATFS_DIR}" PRIVATE "${FATFS_REPAIRS}")

add_library(tinyusb STATIC
    "${TINYUSB_DIR}/tusb.c"
    "${TINYUSB_DIR}/common/tusb_fifo.c"
    "${TINYUSB_DIR}/device/usbd.c"
    "${TINYUSB_DIR}/class/msc/msc_device.c"
    "${TINYUSB_DIR}/portable/synopsys/dwc2/dcd_dwc2.c"
    "${TINYUSB_DIR}/portable/synopsys/dwc2/dwc2_common.c"
)
target_include_directories(tinyusb SYSTEM PUBLIC "${CONFIG_DIR}" "${TINYUSB_DIR}")
target_link_libraries(tinyusb PUBLIC freertos stm32u5)

# libFLAC mixes int and int32_t pointers. Both are 32 bits wide here, but Arm GCC
# defines int32_t as long, so it must not optimise on their being different types.
target_compile_options(libflac PRIVATE -Wno-incompatible-pointer-types -fno-strict-aliasing)

# --- Firmware ----------------------------------------------------------------

# Where to look for music: the whole card, or a folder of it such as "0:/Music".
set(NUNO_MUSIC_ROOT "0:" CACHE STRING "Folder on the microSD card to search for music")
foreach(_target core_audio music_catalog)
  target_compile_definitions(${_target} PUBLIC NUNO_DEFAULT_LIBRARY_PATH="${NUNO_MUSIC_ROOT}")
endforeach()

add_executable(nuno-firmware
    "${CMSIS_DIR}/Source/Templates/gcc/startup_stm32u5a5xx.s"
    src/drivers/cs43131/cs43131_codec.c
    src/platform/audio_i2s.c
    src/platform/audio_task.c
    src/platform/dma.c
    src/platform/filesystem.c
    src/platform/flash_bank.c
    src/platform/gpio.c
    src/platform/i2c.c
    src/platform/library_cache_flash.c
    src/platform/main.c
    src/platform/memory.c
    src/platform/newlib_rtos.c
    src/platform/power.c
    src/platform/screen.c
    src/platform/sd_card.c
    src/core/standby.c
    src/platform/sleep.c
    src/platform/standby.c
    src/platform/storage_flash.c
    src/platform/syscalls.c
    src/platform/system.c
    src/platform/usb_drive.c
    src/platform/wheel_link.c
)
set_target_properties(nuno-firmware PROPERTIES SUFFIX ".elf")
target_compile_options(nuno-firmware PRIVATE $<$<COMPILE_LANGUAGE:C>:-Wall -Wextra>)
set_source_files_properties(src/platform/memory.c PROPERTIES
    COMPILE_OPTIONS "-O2;-fno-tree-loop-distribute-patterns")
target_link_libraries(nuno-firmware PRIVATE
    drivers core_ui core_audio music_catalog usb_share freertos fatfs tinyusb stm32u5 m)

set(LINKER_SCRIPT "${CMSIS_DIR}/Source/Templates/gcc/linker/STM32U5A5xx_FLASH.ld")
target_link_options(nuno-firmware PRIVATE
    "-T${LINKER_SCRIPT}" "-Wl,-Map=nuno-firmware.map" -Wl,--print-memory-usage)
set_target_properties(nuno-firmware PROPERTIES LINK_DEPENDS "${LINKER_SCRIPT}")

add_custom_command(TARGET nuno-firmware POST_BUILD
    COMMAND "${CMAKE_OBJCOPY}" -O ihex $<TARGET_FILE:nuno-firmware> nuno-firmware.hex
    COMMAND "${CMAKE_OBJCOPY}" -O binary $<TARGET_FILE:nuno-firmware> nuno-firmware.bin
    COMMAND "${CMAKE_SIZE_TOOL}" $<TARGET_FILE:nuno-firmware>
    VERBATIM)
