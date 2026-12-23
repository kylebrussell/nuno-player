# Apple Lossless decoder, from Apple. Only the sources that decode.
include(FindPackageHandleStandardArgs)

get_filename_component(NUNO_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(ALAC_SOURCE_DIR "${NUNO_ROOT}/external/alac/codec")

if(NOT EXISTS "${ALAC_SOURCE_DIR}/ALACDecoder.cpp")
  message(FATAL_ERROR "Missing ${ALAC_SOURCE_DIR}\nRun: git submodule update --init --depth 1 external/alac")
endif()

add_library(alac STATIC
    ${ALAC_SOURCE_DIR}/ALACDecoder.cpp
    ${ALAC_SOURCE_DIR}/EndianPortable.c
    ${ALAC_SOURCE_DIR}/dp_dec.c
    ${ALAC_SOURCE_DIR}/matrix_dec.c
    ${NUNO_ROOT}/src/core/audio/alac_fast.c # ours, for the rest
)
target_include_directories(alac SYSTEM PUBLIC "${ALAC_SOURCE_DIR}")
# It only knows the byte order of Intel processors.
target_compile_definitions(alac PRIVATE TARGET_RT_LITTLE_ENDIAN=1)
# Damaged audio makes its sums overflow; they must wrap around, not misbehave.
target_compile_options(alac PRIVATE -w -fwrapv -fno-strict-aliasing
    $<$<CONFIG:RelWithDebInfo>:-O2>)
# For one kind of prediction this shifts by -1, but does not use the result.
set_source_files_properties(${ALAC_SOURCE_DIR}/dp_dec.c PROPERTIES
    COMPILE_OPTIONS "-Dunpc_block=unpc_block_any;-fno-sanitize=shift-exponent")
add_library(LibALAC::ALAC ALIAS alac)

find_package_handle_standard_args(LibALAC DEFAULT_MSG ALAC_SOURCE_DIR)
