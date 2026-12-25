#ifndef NUNO_FATFS_TWO_NAMES_H
#define NUNO_FATFS_TWO_NAMES_H

#include "ff.h"

/* f_rename() writes the new name before it takes the old one away. If the card is unplugged in
 * between, a file or folder has two names. f_unlink() on either would free what both need. */

/* Where the data of a file or folder starts, which is the same for both names. 0 if it is empty. */
FRESULT f_start(const TCHAR *path, DWORD *cluster);
/* Finishes that f_rename(): only the old name goes. The caller has made sure that both start in
 * the same place. FR_EXIST means the two paths identify a single directory entry. */
FRESULT f_forget(const TCHAR *old_name, const TCHAR *new_name);

#endif /* NUNO_FATFS_TWO_NAMES_H */
