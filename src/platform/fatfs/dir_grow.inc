/* Part of ff.c, see fatfs.cmake. FatFs links a folder to its new cluster first, and clears it and
 * ends the chain there afterwards. If the card is unplugged in between, the folder leads to old
 * data or to nowhere. Here the link comes last, so a cut costs no more than the new cluster. */
#if !FF_FS_READONLY
static DWORD dir_grow (	/* 0: No free cluster, 1: Internal error, 0xFFFFFFFF: Disk error, >=2: New cluster# */
	DIR *dp				/* At the folder's last cluster */
)
{
	FFOBJID *obj = &dp->obj;
	FATFS *fs = obj->fs;
	FRESULT res;
	DWORD clst;

#if FF_FS_EXFAT
	if (fs->fs_type == FS_EXFAT) {
		if (fs->free_clst == 0) return 0;
		clst = find_bitmap(fs, dp->clust, 1);
		if (clst == 0 || clst == 0xFFFFFFFF) return clst;
		res = change_bitmap(fs, clst, 1, 1);
		if (res == FR_OK) res = dir_clear(fs, clst);
		/* Even adjoining clusters need a real chain here: a long name may make dir_next()
		 * follow it again before dir_register() stores the size and allocation flags. */
		if (res == FR_OK) {
			if (obj->stat == 2) {	/* It had no chain so far */
				for (DWORD c = obj->sclust; c < dp->clust && res == FR_OK; c++) res = put_fat(fs, c, c + 1);
			}
			if (res == FR_OK) res = put_fat(fs, clst, 0xFFFFFFFF);
			if (res == FR_OK) res = put_fat(fs, dp->clust, clst);
			obj->stat = 0;		/* dir_register() has nothing left to put in the FAT */
			obj->n_frag = 0;
		}
		if (res == FR_OK) {
			fs->last_clst = clst;
			if (fs->free_clst > 0 && fs->free_clst <= fs->n_fatent - 2) fs->free_clst--;
			fs->fsi_flag |= 1;
		}
	} else
#endif
	{
		clst = create_chain(obj, 0);	/* On its own for now */
		if (clst < 2 || clst == 0xFFFFFFFF) return clst;
		res = dir_clear(fs, clst);
		if (res == FR_OK) res = put_fat(fs, dp->clust, clst);
	}
	return res == FR_OK ? clst : res == FR_DISK_ERR ? 0xFFFFFFFF : 1;
}
#endif
