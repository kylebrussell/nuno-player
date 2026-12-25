/* Part of ff.c, see fatfs.cmake. A folder made elsewhere can have its checksum at the
 * end of one sector and its stream at the beginning of the next. A cut between them
 * leaves the new checksum but the old size and flags. Reconstruct only that change,
 * in memory, and require both the checksum and the allocated chain to agree. */
static FRESULT recover_dir_size (DIR *dp)
{
	FATFS *fs = dp->obj.fs;
	BYTE *dirb = fs->dirbuf;
	BYTE flags = dirb[XDIR_GenFlags];
	QWORD old = ld_64(dirb + XDIR_FileSize);
	DWORD bytes = (DWORD)fs->csize * SS(fs);
	DWORD clst = ld_32(dirb + XDIR_FstClus);
	FFOBJID chain = { .fs = fs };	/* dir_grow() always wrote a real FAT chain */

	if (dp->blk_ofs % SS(fs) != SS(fs) - SZDIRE || !(dirb[XDIR_Attr] & AM_DIR)
		|| (flags != 1 && flags != 3) || !old || old >= MAX_DIR_EX || old % bytes
		|| old != ld_64(dirb + XDIR_ValidFileSize)) return FR_INT_ERR;

	/* A name takes at most 19 slots. Only a 512-byte cluster can need a second one. */
	dirb[XDIR_GenFlags] = 1;
	for (DWORD extra = 1; extra <= (bytes == 512 ? 2u : 1u); extra++) {
		DWORD size = (DWORD)old + extra * bytes;
		if (size > MAX_DIR_EX) break;
		for (UINT i = 0; i < 4; i++) {	/* st_64 isn't available on the read-only player */
			dirb[XDIR_FileSize + i] = dirb[XDIR_ValidFileSize + i] = (BYTE)(size >> (8 * i));
		}
		if (xdir_sum(dirb) != ld_16(dirb + XDIR_SetSum)) continue;
		for (DWORD pos = 0; pos < size; pos += bytes) {
			if (clst < 2 || clst >= fs->n_fatent) return FR_INT_ERR;
			DWORD bit = clst - 2;
			if (move_window(fs, fs->bitbase + bit / 8 / SS(fs)) != FR_OK) return FR_DISK_ERR;
			if (!(fs->win[bit / 8 % SS(fs)] & (1u << (bit % 8)))) return FR_INT_ERR;
			DWORD next = get_fat(&chain, clst);
			if (next == 0xFFFFFFFF) return FR_DISK_ERR;
			if (flags == 3 && pos + bytes < old && next != clst + 1) return FR_INT_ERR;
			clst = next;
		}
		if (clst != 0x7FFFFFFF) return FR_INT_ERR;
		return move_window(fs, dp->sect);
	}
	return FR_INT_ERR;
}
