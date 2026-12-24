# FatFs with a few repairs for cards that are unplugged while a folder is being written.
# The submodule stays as it is: a repaired copy of ff.c goes to the build folder.
#
#   include(.../src/platform/fatfs/fatfs.cmake)
#   add_library(fatfs STATIC ${FATFS_SOURCES})   # with FATFS_DIR and this folder to include from
get_filename_component(FATFS_REPAIRS "${CMAKE_CURRENT_LIST_DIR}" ABSOLUTE)
get_filename_component(FATFS_DIR "${FATFS_REPAIRS}/../../../external/fatfs/source" ABSOLUTE)
set(FATFS_SOURCES "${CMAKE_CURRENT_BINARY_DIR}/fatfs/ff.c" "${FATFS_DIR}/ffunicode.c")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${FATFS_DIR}/ff.c")
file(READ "${FATFS_DIR}/ff.c" _fatfs)

function(_fatfs_replace old new)
  string(FIND "${_fatfs}" "${old}" _first)
  string(FIND "${_fatfs}" "${old}" _last REVERSE)
  if(_first LESS 0 OR NOT _first EQUAL _last)
    message(FATAL_ERROR "FatFs changed. Recheck the repairs in src/platform/fatfs/fatfs.cmake against:\n${old}")
  endif()
  string(REPLACE "${old}" "${new}" _fatfs "${_fatfs}")
  set(_fatfs "${_fatfs}" PARENT_SCOPE)
endfunction()

# exFAT: a long name can take two sectors. With only the first one written, the folder could not
# be read from there on. Such a name was never finished, so step over it.
_fatfs_replace([=[
						dp->obj.attr = fs->dirbuf[XDIR_Attr] & AM_MASK;	/* Get attribute */
					}
					break;
]=] [=[
						dp->obj.attr = fs->dirbuf[XDIR_Attr] & AM_MASK;	/* Get attribute */
					}
					if (res != FR_INT_ERR) break;
					res = dir_sdi(dp, dp->blk_ofs);	/* Only half a name: step over it */
					if (res != FR_OK) break;
]=])

# FAT32 and exFAT: a folder that grows led to its new cluster before that was cleared and ended
# the chain. dir_grow() links it last.
_fatfs_replace([=[
					clst = create_chain(&dp->obj, dp->clust);	/* Allocate a cluster */
]=] [=[
					clst = dir_grow(dp);						/* Allocate a cleared cluster */
]=])
_fatfs_replace([=[
					if (dir_clear(fs, clst) != FR_OK) return FR_DISK_ERR;	/* Clean up the stretched table */
]=] "")
_fatfs_replace([=[
/*-----------------------------------------------------------------------*/
/* Directory handling - Move directory table index next                  */
]=] [=[
#include "dir_grow.inc"

/*-----------------------------------------------------------------------*/
/* Directory handling - Move directory table index next                  */
]=])

# exFAT: a folder's size is written after that link. FatFs never looks at it, but computers don't
# show what lies beyond, and a disk repair cuts it off. So correct it before adding a name there.
_fatfs_replace([=[
		if (dp->obj.stat & 4) {			/* Has the directory been stretched by new allocation? */
]=] [=[
		if ((dp->obj.stat & 4) || (dp->obj.sclust != 0 && dp->dptr >= dp->obj.objsize)) {	/* Has the directory been stretched, now or before a cut? */
]=])

# What the dock needs to finish a rename that was cut short. The player only reads.
string(APPEND _fatfs "\n#if !FF_FS_READONLY\n#include \"two_names.inc\"\n#endif\n")

file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/fatfs/ff.c" CONTENT "${_fatfs}" @ONLY)
unset(_fatfs)
