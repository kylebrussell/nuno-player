# Backport TinyUSB's DWC2 host FIFO layout from fcbfb48ea8a3 to 0.21.0.
# Keep the submodule and the player's device-mode build untouched.
set(DOCK_DWC2_DIR "${NUNO_ROOT}/external/tinyusb/src/portable/synopsys/dwc2")
set(DOCK_DWC2_SOURCE "${CMAKE_CURRENT_BINARY_DIR}/hcd_dwc2.c")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${DOCK_DWC2_DIR}/hcd_dwc2.c")
file(READ "${DOCK_DWC2_DIR}/hcd_dwc2.c" _driver)
string(FIND "${_driver}" "static void dfifo_host_init(" _start)
if(_start LESS 0)
  message(FATAL_ERROR "TinyUSB host driver changed. Recheck the dock's FIFO backport.")
endif()
string(SUBSTRING "${_driver}" ${_start} -1 _tail)
string(FIND "${_tail}" "\n}\n" _end)
math(EXPR _length "${_end} + 3")
string(SUBSTRING "${_tail}" 0 ${_length} _original)
string(SHA256 _hash "${_original}")
if(NOT _hash STREQUAL "9d010c8bd79fce8527a661f8c4f1c5afc6439662a5547aea01633626abe30ac4")
  message(FATAL_ERROR "TinyUSB dfifo_host_init changed. Recheck the dock's FIFO backport.")
endif()

# The hardware field encodes channels minus one. RX always starts at word
# zero, so only the DMA reservation and TX FIFOs are allocated from the top.
string(REPLACE "const dwc2_ghwcfg2_t ghwcfg2 = {.value = dwc2->ghwcfg2};"
               "const uint8_t channel_count = dwc2_channel_count(dwc2);" _fifo "${_original}")
string(REPLACE "ghwcfg2.num_host_ch" "channel_count" _fifo "${_fifo}")
string(REPLACE "  dfifo_top -= rxfsiz;\n" "" _fifo "${_fifo}")
if(BUILD_SIM)
  # Run the exact patched function against a fake register block on the host.
  file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/usb_fifo.inc" CONTENT "${_fifo}" @ONLY)
else()
  string(REPLACE "${_original}" "${_fifo}" _driver "${_driver}")
  file(CONFIGURE OUTPUT "${DOCK_DWC2_SOURCE}" CONTENT "${_driver}" @ONLY)
endif()
