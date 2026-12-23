#ifndef NUNO_SIM_STORAGE_FILE_H
#define NUNO_SIM_STORAGE_FILE_H

/* Where the simulator keeps its settings. Until this is called, or after passing
 * NULL, nothing is saved or loaded. */
void StorageFile_SetFolder(const char *folder);

#endif /* NUNO_SIM_STORAGE_FILE_H */
