/* Included at the end of ff.c, see fatfs.cmake. What these do is in two_names.h. */
#include "two_names.h"

FRESULT f_start(const TCHAR *path, DWORD *cluster) {
	FRESULT res;
	FATFS *fs;
	DIR dj;
	DEF_NAMEBUFF

	*cluster = 0;
	res = mount_volume(&path, &fs, 0);
	if (res == FR_OK) {
		dj.obj.fs = fs;
		INIT_NAMEBUFF(fs);
		res = follow_path(&dj, path);
		if (res == FR_OK && (dj.fn[NSFLAG] & NS_NONAME)) res = FR_INVALID_NAME;	/* The root has no name */
		if (res == FR_OK) *cluster = fs->fs_type == FS_EXFAT ? ld_32(fs->dirbuf + XDIR_FstClus) : ld_clust(fs, dj.dir);
		FREE_NAMEBUFF();
	}
	LEAVE_FF(fs, res);
}

FRESULT f_forget(const TCHAR *old_name, const TCHAR *new_name) {
	FRESULT res;
	FATFS *fs;
	DIR dj, up;
	DWORD parent;
	BYTE *dots;
	DEF_NAMEBUFF

	get_ldnumber(&new_name);
	res = mount_volume(&old_name, &fs, FA_WRITE);
	if (res == FR_OK) {
		dj.obj.fs = up.obj.fs = fs;
		INIT_NAMEBUFF(fs);
		res = follow_path(&up, new_name);
		if (res == FR_OK) {
			parent = up.obj.sclust;		/* The folder that the new name is in */
			res = follow_path(&dj, old_name);
			/* A case variant or a short alias can be the very same entry. Keep it. */
			if (res == FR_OK && dj.obj.sclust == parent && dj.dptr == up.dptr) res = FR_EXIST;
		}
		if (res == FR_OK && fs->fs_type != FS_EXFAT && (dj.dir[DIR_Attr] & AM_DIR)) {
			/* A FAT folder knows its parent: that is the last thing f_rename() corrects */
			res = move_window(fs, clst2sect(fs, ld_clust(fs, dj.dir)));
			dots = fs->win + SZDIRE;
			if (res == FR_OK && dots[1] == '.' && ld_clust(fs, dots) != parent) {
				st_clust(fs, dots, parent);
				fs->wflag = 1;
			}
			if (res == FR_OK) res = move_window(fs, dj.sect);
		}
		if (res == FR_OK) res = dir_remove(&dj);
		if (res == FR_OK) res = sync_fs(fs);
		FREE_NAMEBUFF();
	}
	LEAVE_FF(fs, res);
}
