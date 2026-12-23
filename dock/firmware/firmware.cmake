# Firmware image for the Nuno Disc Ripper's main board (STM32U5A5RJT6Q). Included by
# dock/CMakeLists.txt when BUILD_SIM is OFF.
enable_language(ASM)

set(HAL_DIR      "${NUNO_ROOT}/external/stm32u5xx_hal_driver")
set(CMSIS_DIR    "${NUNO_ROOT}/external/cmsis_device_u5")
set(FREERTOS_DIR "${NUNO_ROOT}/external/FreeRTOS")
set(TINYUSB_DIR  "${NUNO_ROOT}/external/tinyusb/src")
set(CONFIG_DIR   "${CMAKE_CURRENT_SOURCE_DIR}/firmware/config")

foreach(_file "${HAL_DIR}/Inc/stm32u5xx_hal.h" "${CMSIS_DIR}/Include/stm32u5a5xx.h"
              "${NUNO_ROOT}/external/cmsis_core/CMSIS/Core/Include/core_cm33.h"
              "${FREERTOS_DIR}/tasks.c" "${FATFS_DIR}/ff.c" "${TINYUSB_DIR}/tusb.c")
  if(NOT EXISTS "${_file}")
    message(FATAL_ERROR "Missing ${_file}\nRun: git submodule update --init --depth 1 external/stm32u5xx_hal_driver external/cmsis_device_u5 external/cmsis_core external/FreeRTOS external/fatfs external/tinyusb")
  endif()
endforeach()

set(HAL_SOURCES "")
foreach(_part hal hal_adc hal_adc_ex hal_cortex hal_dma hal_dma_ex hal_flash hal_flash_ex hal_gpio
              hal_i2c hal_icache hal_pwr hal_pwr_ex hal_rcc hal_rcc_ex hal_spi hal_spi_ex)
  list(APPEND HAL_SOURCES "${HAL_DIR}/Src/stm32u5xx_${_part}.c")
endforeach()
add_library(stm32u5 STATIC "${CMSIS_DIR}/Source/Templates/system_stm32u5xx.c" ${HAL_SOURCES})
target_include_directories(stm32u5 SYSTEM PUBLIC
    "${CONFIG_DIR}" "${HAL_DIR}/Inc" "${CMSIS_DIR}/Include" "${NUNO_ROOT}/external/cmsis_core/CMSIS/Core/Include")
target_compile_definitions(stm32u5 PUBLIC STM32U5A5xx USE_HAL_DRIVER)

# heap_3 allocates with malloc(), as the FLAC encoder does.
add_library(freertos STATIC
    "${FREERTOS_DIR}/tasks.c" "${FREERTOS_DIR}/queue.c" "${FREERTOS_DIR}/list.c"
    "${FREERTOS_DIR}/portable/MemMang/heap_3.c"
    "${FREERTOS_DIR}/portable/GCC/ARM_CM33_NTZ/non_secure/port.c"
    "${FREERTOS_DIR}/portable/GCC/ARM_CM33_NTZ/non_secure/portasm.c")
target_include_directories(freertos SYSTEM PUBLIC
    "${CONFIG_DIR}" "${FREERTOS_DIR}/include" "${FREERTOS_DIR}/portable/GCC/ARM_CM33_NTZ/non_secure")

include("${CMAKE_CURRENT_LIST_DIR}/usb_dwc2.cmake")
add_library(tinyusb STATIC
    "${TINYUSB_DIR}/tusb.c" "${TINYUSB_DIR}/common/tusb_fifo.c"
    "${TINYUSB_DIR}/host/usbh.c" "${TINYUSB_DIR}/host/hub.c"
    "${DOCK_DWC2_SOURCE}" "${DOCK_DWC2_DIR}/dwc2_common.c")
target_include_directories(tinyusb PRIVATE "${DOCK_DWC2_DIR}")
target_include_directories(tinyusb SYSTEM PUBLIC "${CONFIG_DIR}" "${TINYUSB_DIR}")
target_link_libraries(tinyusb PUBLIC freertos stm32u5)

# See the same line in cmake/firmware.cmake.
target_compile_options(libflac PRIVATE -Wno-incompatible-pointer-types -fno-strict-aliasing)

# The encoder and the checksums run all the time while copying.
target_compile_options(libflac PRIVATE -O3)
target_compile_options(ripper PRIVATE -O2)

add_executable(nuno-dock
    "${CMSIS_DIR}/Source/Templates/gcc/startup_stm32u5a5xx.s"
    firmware/flash_update.c
    firmware/front.c
    firmware/main.c
    firmware/usb_ports.c
    "${NUNO_ROOT}/src/platform/memory.c"
    "${NUNO_ROOT}/src/platform/newlib_rtos.c"
    "${NUNO_ROOT}/src/platform/system.c"
)
set_target_properties(nuno-dock PROPERTIES SUFFIX ".elf")
target_include_directories(nuno-dock PRIVATE firmware)
target_compile_options(nuno-dock PRIVATE $<$<COMPILE_LANGUAGE:C>:-Wall -Wextra>)
set_source_files_properties("${NUNO_ROOT}/src/platform/memory.c" PROPERTIES
    COMPILE_OPTIONS "-O2;-fno-tree-loop-distribute-patterns")
target_link_libraries(nuno-dock PRIVATE ripper tinyusb freertos stm32u5 m)

set(LINKER_SCRIPT "${CMSIS_DIR}/Source/Templates/gcc/linker/STM32U5A5xx_FLASH.ld")
target_link_options(nuno-dock PRIVATE
    "-T${LINKER_SCRIPT}" "-Wl,-Map=nuno-dock.map" -Wl,--print-memory-usage)
set_target_properties(nuno-dock PROPERTIES LINK_DEPENDS "${LINKER_SCRIPT}")

# nuno-dock.hex for a programmer, dock.bin for the player's card.
find_package(Python3 COMPONENTS Interpreter REQUIRED)
add_custom_command(TARGET nuno-dock POST_BUILD
    COMMAND "${CMAKE_OBJCOPY}" -O ihex $<TARGET_FILE:nuno-dock> nuno-dock.hex
    COMMAND "${CMAKE_OBJCOPY}" -O binary $<TARGET_FILE:nuno-dock> nuno-dock.raw.bin
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/pack_firmware.py" nuno-dock.raw.bin dock.bin
    COMMAND "${CMAKE_SIZE_TOOL}" $<TARGET_FILE:nuno-dock>
    VERBATIM)
