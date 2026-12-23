cmake_minimum_required(VERSION 3.20)

# Two builds share this file:
#   BUILD_SIM=ON  (default)  desktop simulator, plus host tests
#   BUILD_SIM=OFF            firmware for the nuno-mini board (STM32U5A5)
option(BUILD_SIM "Build the SDL simulator instead of the firmware" ON)
option(BUILD_TESTS "Build the host tests (simulator build only)" ON)

if(BUILD_SIM)
  if(DEFINED CMAKE_TOOLCHAIN_FILE AND CMAKE_TOOLCHAIN_FILE)
    message(FATAL_ERROR "BUILD_SIM is ON, but CMAKE_TOOLCHAIN_FILE is set to '${CMAKE_TOOLCHAIN_FILE}'. Delete your build directory or re-run CMake without specifying a toolchain file.")
  endif()
else()
  set(CMAKE_TOOLCHAIN_FILE "${CMAKE_CURRENT_SOURCE_DIR}/cmake/arm-none-eabi-gcc.cmake")
endif()

project(nuno-player C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "" FORCE)
endif()

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake/modules")

# Audio decoder library (vendored) for FLAC support.
find_package(LibFLAC REQUIRED)

# --- Portable libraries ------------------------------------------------------

# Chip drivers. They reach the hardware only through nuno/platform.h.
add_library(drivers
    src/drivers/bq25622/bq25622.c
    src/drivers/cs43131/cs43131.c
    src/drivers/iqs7222a/iqs7222a.c
    src/drivers/max17048/max17048.c
    src/drivers/st7789/st7789.c
)
target_include_directories(drivers PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

add_library(music_catalog
    src/core/audio/music_catalog.c
    src/core/audio/track_tags.c
)
target_include_directories(music_catalog PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

add_library(core_audio
    src/core/audio/audio_pipeline.c
    src/core/audio/audio_buffer.c
    src/core/audio/music_library.c
    src/core/audio/format_decoder.c
)
target_include_directories(core_audio PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/external/minimp3"
)
target_compile_definitions(core_audio PUBLIC MINIMP3_IMPLEMENTATION)
target_link_libraries(core_audio PUBLIC
    music_catalog
    LibFLAC::FLAC
)

add_library(image STATIC
    src/core/image/image.c
    src/core/image/jpeg.c
    src/core/image/jpeg_coefficients.c
    src/core/image/jpeg_idct.c
    src/core/image/png.c
    src/core/image/scale.c
)
target_include_directories(image PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")

add_library(usb_share src/core/usb/usb_share.c)
target_include_directories(usb_share PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")

add_library(core_ui
    src/core/input/click_wheel.c
    src/core/input/controls.c
    src/core/ui/font5x7.c
    src/core/ui/input_mapper.c
    src/core/ui/menu_items.c
    src/core/ui/menu_renderer.c
    src/core/ui/nuno_mini_profile.c
    src/core/ui/ui_state.c
    src/core/ui/ui_tasks.c
)
target_include_directories(core_ui PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/core/ui"
)
target_link_libraries(core_ui PUBLIC music_catalog)

if(NOT BUILD_SIM)
  include(cmake/firmware.cmake)
  return()
endif()

# --- Simulator ---------------------------------------------------------------

find_package(SDL2 REQUIRED)

add_compile_definitions(BUILD_SIM)
# Point default library path to absolute assets dir at build time for sim
target_compile_definitions(core_audio PUBLIC NUNO_DEFAULT_LIBRARY_PATH="${CMAKE_CURRENT_SOURCE_DIR}/assets/music")
target_compile_definitions(music_catalog PUBLIC NUNO_DEFAULT_LIBRARY_PATH="${CMAKE_CURRENT_SOURCE_DIR}/assets/music")
# The catalog's view of the file system on a desktop computer.
set(HOST_CATALOG_SOURCES
    src/platform/sim/folder_posix.c
    src/platform/sim/library_cache_none.c
)

add_executable(nuno-sim
    src/platform/sim/main_ui_test.c
    src/platform/sim/sdl_mock_display.c
    src/platform/sim/device_profiles.c
    src/platform/sim/platform_sim.c
    src/platform/sim/audio_controller.c
    src/platform/filesystem.c
    src/platform/sim/audio_codec_sim.c
    ${HOST_CATALOG_SOURCES}
)
target_include_directories(nuno-sim PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/core/ui"
)
target_link_libraries(nuno-sim
    core_audio
    core_ui
    music_catalog
    SDL2::SDL2
)
if (TARGET SDL2::SDL2main)
  target_link_libraries(nuno-sim SDL2::SDL2main)
endif()
if (TARGET SDL2::SDL2)
  get_target_property(_sdl2_includes SDL2::SDL2 INTERFACE_INCLUDE_DIRECTORIES)
  if (_sdl2_includes)
    set(_sdl2_parent_dirs "")
    foreach(_dir IN LISTS _sdl2_includes)
      get_filename_component(_parent "${_dir}" DIRECTORY)
      list(APPEND _sdl2_parent_dirs ${_parent})
    endforeach()
    list(REMOVE_DUPLICATES _sdl2_parent_dirs)
    target_include_directories(nuno-sim PRIVATE ${_sdl2_parent_dirs})
  endif()
endif()

install(TARGETS nuno-sim RUNTIME DESTINATION bin)

# --- Host tests --------------------------------------------------------------

if(BUILD_TESTS)
  if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/external/unity/src/unity.c")
    message(FATAL_ERROR "Tests need Unity: git submodule update --init external/unity (or configure with -DBUILD_TESTS=OFF)")
  endif()
  enable_testing()
  add_library(unity STATIC external/unity/src/unity.c)
  target_include_directories(unity PUBLIC external/unity/src)

  function(nuno_test name)
    add_executable(${name} ${ARGN})
    target_link_libraries(${name} PRIVATE unity m)
    target_compile_options(${name} PRIVATE -Wall -Wextra)
    add_test(NAME ${name} COMMAND ${name})
  endfunction()

  nuno_test(test_drivers tests/host/test_drivers.c tests/host/fake_board.c
      src/drivers/cs43131/cs43131_codec.c)
  target_link_libraries(test_drivers PRIVATE drivers)

  nuno_test(test_power tests/host/test_power.c tests/host/fake_board.c src/platform/power.c)
  target_include_directories(test_power BEFORE PRIVATE tests/host/fake_power)
  target_link_libraries(test_power PRIVATE drivers)

  nuno_test(test_controls tests/host/test_controls.c
      src/core/input/click_wheel.c src/core/input/controls.c
      src/core/ui/input_mapper.c)
  target_include_directories(test_controls PRIVATE include src/core/ui)

  nuno_test(test_catalog tests/host/test_catalog.c
      src/core/audio/music_catalog.c src/core/audio/track_tags.c
      src/platform/sim/folder_posix.c)
  target_include_directories(test_catalog PRIVATE include)
  target_compile_definitions(test_catalog PRIVATE NUNO_CATALOG_BYTES=8192u
      NUNO_SAMPLE_MUSIC="${CMAKE_CURRENT_SOURCE_DIR}/assets/music")

  nuno_test(test_image tests/host/test_image.c)
  target_link_libraries(test_image PRIVATE image)

  nuno_test(test_usb_share tests/host/test_usb_share.c)
  target_link_libraries(test_usb_share PRIVATE usb_share)

  set(TINYUSB_SRC "${CMAKE_CURRENT_SOURCE_DIR}/external/tinyusb/src")
  if(EXISTS "${TINYUSB_SRC}/tusb.c")
    nuno_test(test_usb_drive tests/host/test_usb_drive.c src/platform/sd_card.c
        "${TINYUSB_SRC}/tusb.c" "${TINYUSB_SRC}/common/tusb_fifo.c"
        "${TINYUSB_SRC}/device/usbd.c" "${TINYUSB_SRC}/class/msc/msc_device.c")
    target_include_directories(test_usb_drive BEFORE PRIVATE tests/host/fake_usb include)
    # TinyUSB's portable memory access, which sanitizers do not object to.
    target_compile_options(test_usb_drive PRIVATE -U__ARM_FEATURE_UNALIGNED)
    target_include_directories(test_usb_drive SYSTEM PRIVATE "${TINYUSB_SRC}")
  endif()

  nuno_test(test_library_cache tests/host/test_library_cache.c
      src/platform/library_cache_flash.c)
  target_include_directories(test_library_cache BEFORE PRIVATE tests/host/fake_flash include)

  nuno_test(test_playback tests/host/test_playback.c src/platform/filesystem.c
      ${HOST_CATALOG_SOURCES})
  target_link_libraries(test_playback PRIVATE core_audio ${CMAKE_DL_LIBS})
  target_compile_definitions(test_playback PRIVATE NUNO_TEST_MP3="${CMAKE_CURRENT_SOURCE_DIR}/assets/music/bach/open-goldberg-variations/Kimiko_Ishizaka_-_Open_Goldberg_Variations_-_01_Aria.mp3")

  nuno_test(test_stream tests/host/test_stream.c tests/host/fake_board.c
      src/platform/dma.c src/drivers/cs43131/cs43131_codec.c
      src/platform/filesystem.c ${HOST_CATALOG_SOURCES})
  target_link_libraries(test_stream PRIVATE core_audio drivers)

  nuno_test(test_transport tests/host/test_transport.c src/platform/dma.c)
  target_include_directories(test_transport PRIVATE include)

  nuno_test(test_display tests/host/test_display.c src/platform/display_fb.c
      ${HOST_CATALOG_SOURCES})
  target_link_libraries(test_display PRIVATE core_ui)
  target_compile_definitions(test_display PRIVATE NUNO_SAMPLE_MUSIC="${CMAKE_CURRENT_SOURCE_DIR}/assets/music")
endif()
