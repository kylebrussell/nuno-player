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

project(nuno-player C CXX) # C++ is for the AAC and ALAC decoders only

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 11)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "" FORCE)
endif()

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake/modules")

# Audio decoder libraries (vendored).
find_package(LibFLAC REQUIRED)
find_package(LibALAC REQUIRED)
find_package(LibFDKAAC REQUIRED)

# --- Portable libraries ------------------------------------------------------

# Chip drivers. They reach the hardware only through nuno/platform.h.
add_library(drivers
    src/drivers/apple_wheel/apple_wheel.c
    src/drivers/bq25622/bq25622.c
    src/drivers/cs43131/cs43131.c
    src/drivers/max17048/max17048.c
    src/drivers/st7789/st7789.c
)
target_include_directories(drivers PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

# File layouts that the tag reader and the decoders both need.
set(TAG_SOURCES
    src/core/text/latin.c
    src/core/audio/mp3_frame.c
    src/core/audio/mp4_file.c
    src/core/audio/pcm_file.c
)

add_library(music_catalog
    src/core/audio/music_catalog.c
    src/core/audio/track_tags.c
    ${TAG_SOURCES}
)
target_include_directories(music_catalog PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

add_library(core_audio
    src/core/audio/audio_pipeline.c
    src/core/audio/audio_buffer.c
    src/core/audio/audio_eq.c
    src/core/audio/music_library.c
    src/core/audio/format_decoder.c
    src/core/audio/aac_codec.c
    src/core/audio/alac_codec.cpp
    src/core/audio/decoder_flac.c
    src/core/audio/decoder_m4a.c
    src/core/audio/decoder_mp3.c
    src/core/audio/decoder_pcm.c
    src/core/audio/upsampler.c
)
target_include_directories(core_audio PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_include_directories(core_audio SYSTEM PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/external/minimp3")
# The device has no double-precision hardware: a double slipping into per-sample
# code would cost more than the decoder does.
foreach(_target music_catalog core_audio)
  target_compile_options(${_target} PRIVATE -Wall -Wextra -Wdouble-promotion)
endforeach()
target_link_libraries(core_audio PUBLIC
    music_catalog
    LibFLAC::FLAC
    LibALAC::ALAC
    LibFDKAAC::FDKAAC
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
    src/core/rip_status.c
    src/core/settings.c
    src/core/ui/artwork.c
    src/core/ui/cover_flow_view.c
    src/core/ui/font_mini.c
    src/core/ui/input_mapper.c
    src/core/ui/menu_renderer.c
    src/core/ui/now_playing_view.c
    src/core/ui/nuno_mini_profile.c
    src/core/ui/playing_memory.c
    src/core/ui/rip_view.c
    src/core/ui/themes.c
    src/core/ui/ui_draw.c
    src/core/ui/ui_font.c
    src/core/ui/ui_state.c
    src/core/ui/ui_tasks.c
    src/platform/display_fb.c
)
target_include_directories(core_ui PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/core/ui"
)
target_link_libraries(core_ui PUBLIC core_audio image m)
target_compile_options(core_ui PRIVATE -Wall -Wextra -Wdouble-promotion)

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

set(SIM_AUDIO_SOURCES
    src/platform/sim/storage_file.c
    src/platform/sim/platform_sim.c
    src/platform/sim/audio_controller.c
    src/platform/filesystem.c
    src/platform/sim/audio_codec_sim.c
    ${HOST_CATALOG_SOURCES}
)
add_executable(nuno-sim
    src/platform/sim/main_ui_test.c
    src/platform/sim/sim_window.c
    src/core/ui/font5x7.c
    src/platform/sim/device_profiles.c
    ${SIM_AUDIO_SOURCES}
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

  nuno_test(test_power tests/host/test_power.c tests/host/fake_board.c src/platform/power.c
      src/core/standby.c src/platform/standby.c)
  target_include_directories(test_power BEFORE PRIVATE tests/host/fake_power)
  target_link_libraries(test_power PRIVATE drivers)

  nuno_test(test_controls tests/host/test_controls.c tests/host/fake_board.c
      src/core/input/click_wheel.c src/core/input/controls.c
      src/core/ui/input_mapper.c)
  target_include_directories(test_controls PRIVATE include src/core/ui)
  target_link_libraries(test_controls PRIVATE drivers)

  nuno_test(test_catalog tests/host/test_catalog.c
      src/core/audio/music_catalog.c src/core/audio/track_tags.c ${TAG_SOURCES}
      src/platform/sim/folder_posix.c)
  target_include_directories(test_catalog PRIVATE include src)
  target_compile_definitions(test_catalog PRIVATE NUNO_CATALOG_BYTES=16384u
      NUNO_SAMPLE_MUSIC="${CMAKE_CURRENT_SOURCE_DIR}/assets/music")

  nuno_test(test_image tests/host/test_image.c)
  target_link_libraries(test_image PRIVATE image)

  nuno_test(test_usb_share tests/host/test_usb_share.c)
  target_link_libraries(test_usb_share PRIVATE usb_share)

  set(TINYUSB_SRC "${CMAKE_CURRENT_SOURCE_DIR}/external/tinyusb/src")
  if(EXISTS "${TINYUSB_SRC}/tusb.c")
    nuno_test(test_usb_drive tests/host/test_usb_drive.c src/platform/sd_card.c src/core/rip_status.c
        "${TINYUSB_SRC}/tusb.c" "${TINYUSB_SRC}/common/tusb_fifo.c"
        "${TINYUSB_SRC}/device/usbd.c" "${TINYUSB_SRC}/class/msc/msc_device.c")
    target_include_directories(test_usb_drive BEFORE PRIVATE tests/host/fake_usb include)
    # TinyUSB's portable memory access, which sanitizers do not object to.
    target_compile_options(test_usb_drive PRIVATE -U__ARM_FEATURE_UNALIGNED)
    target_include_directories(test_usb_drive SYSTEM PRIVATE "${TINYUSB_SRC}")
  endif()

  nuno_test(test_flash tests/host/test_flash.c src/platform/flash_bank.c
      src/platform/library_cache_flash.c src/platform/storage_flash.c)
  target_include_directories(test_flash BEFORE PRIVATE tests/host/fake_flash include)

  find_package(Threads REQUIRED)
  nuno_test(test_audio_buffer tests/host/test_audio_buffer.c
      src/core/audio/audio_buffer.c src/core/audio/audio_eq.c)
  target_include_directories(test_audio_buffer PRIVATE include)
  target_compile_definitions(test_audio_buffer PRIVATE malloc=test_malloc free=test_free)
  target_link_libraries(test_audio_buffer PRIVATE Threads::Threads)

  nuno_test(test_audio_eq tests/host/test_audio_eq.c src/core/audio/audio_eq.c)
  target_include_directories(test_audio_eq PRIVATE include)

  nuno_test(test_playback tests/host/test_playback.c src/platform/filesystem.c
      ${HOST_CATALOG_SOURCES})
  target_link_libraries(test_playback PRIVATE core_audio ${CMAKE_DL_LIBS})
  target_compile_definitions(test_playback PRIVATE NUNO_TEST_MP3="${CMAKE_CURRENT_SOURCE_DIR}/assets/music/bach/open-goldberg-variations/Kimiko_Ishizaka_-_Open_Goldberg_Variations_-_01_Aria.mp3")

  nuno_test(test_memory tests/host/test_memory.c)
  target_include_directories(test_memory PRIVATE src)

  nuno_test(test_track_tags tests/host/test_track_tags.c)
  target_link_libraries(test_track_tags PRIVATE core_audio)

  nuno_test(test_damaged_files tests/host/test_damaged_files.c)
  target_link_libraries(test_damaged_files PRIVATE core_audio)

  nuno_test(test_m4a tests/host/test_m4a.c)
  target_link_libraries(test_m4a PRIVATE core_audio)

  nuno_test(test_decoders tests/host/test_decoders.c)
  target_link_libraries(test_decoders PRIVATE core_audio)

  nuno_test(test_stream tests/host/test_stream.c tests/host/fake_board.c
      src/platform/dma.c src/drivers/cs43131/cs43131_codec.c
      src/platform/filesystem.c ${HOST_CATALOG_SOURCES})
  target_link_libraries(test_stream PRIVATE core_audio drivers)

  nuno_test(test_transport tests/host/test_transport.c src/platform/dma.c)
  target_include_directories(test_transport PRIVATE include)

  nuno_test(test_sim_audio tests/host/test_sim_audio.c ${SIM_AUDIO_SOURCES})
  target_link_libraries(test_sim_audio PRIVATE core_ui SDL2::SDL2)
  target_include_directories(test_sim_audio PRIVATE ${_sdl2_parent_dirs})
  set_tests_properties(test_sim_audio PROPERTIES TIMEOUT 15)

  nuno_test(test_display tests/host/test_display.c src/platform/filesystem.c
      ${HOST_CATALOG_SOURCES})
  target_link_libraries(test_display PRIVATE core_ui)
  target_compile_definitions(test_display PRIVATE NUNO_SAMPLE_MUSIC="${CMAKE_CURRENT_SOURCE_DIR}/assets/music")
endif()
