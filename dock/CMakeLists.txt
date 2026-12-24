cmake_minimum_required(VERSION 3.20)

# The Nuno Disc Ripper. Two builds, like the player's:
#   BUILD_SIM=ON  (default)  the ripper as a program for this computer, plus its tests
#   BUILD_SIM=OFF            firmware for the dock's board (STM32U5A5)
option(BUILD_SIM "Build for this computer instead of the dock" ON)

get_filename_component(NUNO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
if(NOT BUILD_SIM)
  set(CMAKE_TOOLCHAIN_FILE "${NUNO_ROOT}/cmake/arm-none-eabi-gcc.cmake")
endif()

project(nuno-dock C)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "" FORCE)
endif()

list(APPEND CMAKE_MODULE_PATH "${NUNO_ROOT}/cmake/modules")
find_package(LibFLAC REQUIRED)

# The FAT and exFAT file system, here with writing (the player only reads).
include("${NUNO_ROOT}/src/platform/fatfs/fatfs.cmake")
add_library(fatfs STATIC ${FATFS_SOURCES})
target_include_directories(fatfs SYSTEM PUBLIC firmware/config "${FATFS_DIR}" "${FATFS_REPAIRS}")
if(BUILD_SIM)
  target_compile_definitions(fatfs PUBLIC FF_USE_MKFS=1)
endif()

# Everything that needs no hardware.
add_library(ripper STATIC
    core/album.c
    core/bot.c
    core/checksum.c
    core/fat_files.c
    core/files.c
    core/flac_writer.c
    core/lights.c
    core/loudness.c
    core/mmc.c
    core/names_db.c
    core/offsets.c
    core/ripper.c
    core/secure_reader.c
    core/session.c
    core/toc.c
    core/update.c
    core/usb_drives.c
)
target_include_directories(ripper PUBLIC core "${NUNO_ROOT}/include")
target_compile_options(ripper PRIVATE -Wall -Wextra)
target_compile_definitions(ripper PRIVATE _GNU_SOURCE)
target_link_libraries(ripper PUBLIC LibFLAC::FLAC fatfs m)

if(NOT BUILD_SIM)
  include(firmware/firmware.cmake)
  return()
endif()

add_library(sim STATIC sim/posix_files.c sim/sim_drive.c sim/sim_usb.c)
target_include_directories(sim PUBLIC sim)
target_link_libraries(sim PUBLIC ripper)

add_executable(nuno-rip sim/main.c)
target_compile_options(nuno-rip PRIVATE -Wall -Wextra)
target_link_libraries(nuno-rip PRIVATE sim)

enable_testing()
add_library(unity STATIC "${NUNO_ROOT}/external/unity/src/unity.c")
target_include_directories(unity PUBLIC "${NUNO_ROOT}/external/unity/src")

foreach(_test test_card_cuts test_disc test_dock test_reader test_ripper test_usb)
  add_executable(${_test} tests/${_test}.c)
  target_compile_options(${_test} PRIVATE -Wall -Wextra)
  target_link_libraries(${_test} PRIVATE sim unity)
endforeach()
foreach(_test test_disc test_dock test_reader test_usb)
  add_test(NAME ${_test} COMMAND ${_test})
endforeach()
if(EXISTS "${NUNO_ROOT}/external/tinyusb/src/portable/synopsys/dwc2/hcd_dwc2.c")
  include(firmware/usb_dwc2.cmake)
  target_include_directories(test_usb PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
  target_compile_definitions(test_usb PRIVATE TEST_USB_FIFO=1)
endif()

# The file system by itself, on a card in memory.
add_executable(test_fatfs tests/test_fatfs.c)
target_compile_options(test_fatfs PRIVATE -Wall -Wextra)
target_link_libraries(test_fatfs PRIVATE fatfs unity)
add_test(NAME test_fatfs COMMAND test_fatfs)

# These copy the same few discs thousands of times. In parts, so that ctest -j can run them side by side.
foreach(_part all stopped unread cut cut_other cut_dirty faults theirs
              answers_first answers_same answers_new answers_late answers_waited answers_cover)
  add_test(NAME test_ripper_${_part} COMMAND test_ripper ${_part})
endforeach()
foreach(_volume fat32 exfat)
  foreach(_situation first same long late waited)
    foreach(_then fine scratched other_disc hiccup)
      add_test(NAME test_card_cuts_${_volume}_${_situation}_${_then} COMMAND test_card_cuts ${_volume} ${_situation} ${_then})
    endforeach()
    # Two things go wrong. All of these together take ten minutes or more, so this is one in eight.
    foreach(_then card_errors cut_again)
      add_test(NAME test_card_cuts_${_volume}_${_situation}_${_then} COMMAND test_card_cuts ${_volume} ${_situation} ${_then} 0/8)
    endforeach()
  endforeach()
endforeach()

find_package(Python3 3.9 COMPONENTS Interpreter)
if(Python3_FOUND)
  add_test(NAME test_nuno_discs COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_nuno_discs.py")
  set_tests_properties(test_nuno_discs PROPERTIES
    ENVIRONMENT "NUNO_RIP=$<TARGET_FILE:nuno-rip>;TEST_DISC=$<TARGET_FILE:test_disc>")
endif()
