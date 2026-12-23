/* Only raw access is exercised, so no volume is mounted. */
#ifndef FAKE_FF_H
#define FAKE_FF_H

#define FF_VOLUMES    1
#define FF_FS_TIMEOUT 1000
#define FR_OK         0
typedef int FATFS;
#define f_mount(fs, name, mount) ((void)(fs), FR_OK)

#endif
