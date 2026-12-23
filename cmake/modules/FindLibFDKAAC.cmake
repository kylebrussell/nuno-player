# AAC decoder, from Fraunhofer. Only the sources that decode.
include(FindPackageHandleStandardArgs)

get_filename_component(NUNO_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(FDK_SOURCE_DIR "${NUNO_ROOT}/external/fdk-aac")

if(NOT EXISTS "${FDK_SOURCE_DIR}/libAACdec/src/aacdecoder_lib.cpp")
  message(FATAL_ERROR "Missing ${FDK_SOURCE_DIR}\nRun: git submodule update --init --depth 1 external/fdk-aac")
endif()

set(FDK_SOURCES)
foreach(_lib AACdec ArithCoding FDK MpegTPDec PCMutils SBRdec SYS)
  file(GLOB _sources CONFIGURE_DEPENDS "${FDK_SOURCE_DIR}/lib${_lib}/src/*.cpp")
  list(APPEND FDK_SOURCES ${_sources})
endforeach()

# Ours take the place of these, for less memory; see the comments in each.
set(FDK_PORT_DIR "${NUNO_ROOT}/src/core/audio/fdk")
list(REMOVE_ITEM FDK_SOURCES
    "${FDK_SOURCE_DIR}/libAACdec/src/aac_ram.cpp"
    "${FDK_SOURCE_DIR}/libAACdec/src/aacdecoder.cpp"
    "${FDK_SOURCE_DIR}/libFDK/src/FDK_qmf_domain.cpp"
    "${FDK_SOURCE_DIR}/libMpegTPDec/src/tpdec_lib.cpp"
    "${FDK_SOURCE_DIR}/libPCMutils/src/limiter.cpp")
set(_ours "${FDK_PORT_DIR}/fdk_ram.cpp" "${FDK_PORT_DIR}/fdk_checked_qmf.cpp"
    "${FDK_PORT_DIR}/fdk_less_stack.cpp" "${FDK_PORT_DIR}/fdk_small_input.cpp" "${FDK_PORT_DIR}/fdk_left_out.cpp")
list(APPEND FDK_SOURCES ${_ours})
set_source_files_properties(${_ours} PROPERTIES INCLUDE_DIRECTORIES
    "${FDK_SOURCE_DIR}/libAACdec/src;${FDK_SOURCE_DIR}/libFDK/src;${FDK_SOURCE_DIR}/libMpegTPDec/src")

add_library(fdkaac STATIC ${FDK_SOURCES})
foreach(_lib AACdec ArithCoding DRCdec FDK MpegTPDec PCMutils SACdec SBRdec SYS)
  target_include_directories(fdkaac SYSTEM PRIVATE "${FDK_SOURCE_DIR}/lib${_lib}/include")
endforeach()
target_include_directories(fdkaac SYSTEM INTERFACE "${FDK_PORT_DIR}"
    "${FDK_SOURCE_DIR}/libAACdec/include" "${FDK_SOURCE_DIR}/libSYS/include")
target_compile_options(fdkaac PRIVATE -w -include "${FDK_PORT_DIR}/fdk_config.h" -fwrapv -fno-strict-aliasing
    -fno-exceptions -fno-rtti $<$<CONFIG:RelWithDebInfo>:-O2>)

add_library(LibFDKAAC::FDKAAC ALIAS fdkaac)

find_package_handle_standard_args(LibFDKAAC DEFAULT_MSG FDK_SOURCE_DIR)
