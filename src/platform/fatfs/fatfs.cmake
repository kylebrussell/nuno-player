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

# exFAT: keep the checksum and stream (size, first cluster) in the same sector. Otherwise
# a cut while updating the size of a growing folder can hide it and everything inside it.
# Skip a lone last slot, replacing an end marker with an inactive entry so reads continue.
_fatfs_replace([=[
				if (++n == n_ent) break;	/* Is a block of contiguous free entries found? */
]=] [=[
#if FF_FS_EXFAT
				if (fs->fs_type == FS_EXFAT && n_ent > 1 && n == 0 && dp->dptr % SS(fs) == SS(fs) - SZDIRE) {
					if (dp->dir[XDIR_Type] == 0) {
						dp->dir[XDIR_Type] = ET_FILEDIR & 0x7F;
						fs->wflag = 1;
					}
				} else
#endif
				if (++n == n_ent) break;	/* Is a block of contiguous free entries found? */
]=])

# Another writer may already have put a folder across that boundary. Recognize an
# interrupted size update on read, then finish it before changing the chain again.
_fatfs_replace([=[
static FRESULT load_xdir (	/* FR_INT_ERR: invalid entry block */
]=] [=[
#include "dir_recover.inc"

static FRESULT load_xdir (	/* FR_INT_ERR: invalid entry block */
]=])
_fatfs_replace([=[
		if (xdir_sum(dirb) != ld_16(dirb + XDIR_SetSum)) return FR_INT_ERR;
]=] [=[
		if (xdir_sum(dirb) != ld_16(dirb + XDIR_SetSum)) return recover_dir_size(dp);
]=])
_fatfs_replace([=[
		n_ent = (len + 14) / 15 + 2;	/* Number of entries to allocate (85+C0+C1s) */
]=] [=[
		if (dp->obj.sclust && dp->obj.c_ofs % SS(fs) == SS(fs) - SZDIRE) {
			DIR dj;
			res = load_obj_xdir(&dj, &dp->obj);
			if (res == FR_OK) res = store_xdir(&dj);
			if (res != FR_OK) return res;
		}
		n_ent = (len + 14) / 15 + 2;	/* Number of entries to allocate (85+C0+C1s) */
]=])
# Write only changed entries. In particular, the check above rarely needs a write.
_fatfs_replace([=[
		memcpy(dp->dir, dirb, SZDIRE);
		dp->obj.fs->wflag = 1;
]=] [=[
		if (memcmp(dp->dir, dirb, SZDIRE) != 0) {
			memcpy(dp->dir, dirb, SZDIRE);
			dp->obj.fs->wflag = 1;
		}
]=])

# exFAT: a long name can span sectors. With only the first one written, the folder could not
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
# A 255-character name takes 19 slots and can need two new 512-byte clusters.
_fatfs_replace([=[
				dp->obj.objsize += (DWORD)fs->csize * SS(fs);		/* Increase the directory size by cluster size */
]=] [=[
				DWORD cluster_bytes = (DWORD)fs->csize * SS(fs);
				dp->obj.objsize = (dp->dptr / cluster_bytes + 1) * cluster_bytes;
]=])

# FAT: remove the short entry before its long name. Otherwise a cut between sectors can
# leave a moved song listed under its short alias in the hidden album. Cleaning up that
# alias with f_unlink would free the song that is now in /Music.
_fatfs_replace([=[
	DWORD last = dp->dptr;

	res = (dp->blk_ofs == 0xFFFFFFFF) ? FR_OK : dir_sdi(dp, dp->blk_ofs);	/* Goto top of the entry block if LFN is exist */
]=] [=[
	DWORD last = dp->dptr;

	if (fs->fs_type != FS_EXFAT && dp->blk_ofs < last) {
		res = move_window(fs, dp->sect);
		if (res != FR_OK) return res;
		dp->dir[DIR_Name] = DDEM;
		fs->wflag = 1;
		last -= SZDIRE;	/* Only the long name remains */
	}
	res = (dp->blk_ofs == 0xFFFFFFFF) ? FR_OK : dir_sdi(dp, dp->blk_ofs);	/* Goto top of the entry block if LFN is exist */
]=])

# What the dock needs to finish a rename that was cut short. The player only reads.
string(APPEND _fatfs "\n#if !FF_FS_READONLY\n#include \"two_names.inc\"\n#endif\n")

file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/fatfs/ff.c" CONTENT "${_fatfs}" @ONLY)
unset(_fatfs)
