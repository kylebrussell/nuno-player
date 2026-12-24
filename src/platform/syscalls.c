/*
 * What newlib needs from the system: files (the SD card through FatFs) and a debug
 * console on the SWO pin. The heap and the locks are in newlib_rtos.c.
 */

#include "nuno/board_config.h"
#include "nuno/filesystem.h"

#include "FreeRTOS.h"
#include "task.h"

#include "ff.h"

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* --- Files ------------------------------------------------------------ */

#define FIRST_FILE 3    /* 0..2 are the console */
#define MAX_FILES  6
#define FILE_BLOCK 4096 /* stdio buffer size; the card likes larger reads */

static FIL s_files[MAX_FILES];
static bool s_in_use[MAX_FILES];

static int fail(int code) {
    errno = code;
    return -1;
}

static FIL *file_for(int fd) {
    int index = fd - FIRST_FILE;
    return (index >= 0 && index < MAX_FILES && s_in_use[index]) ? &s_files[index] : NULL;
}

int _open(const char *path, int flags, ...) {
    if ((flags & O_ACCMODE) != O_RDONLY) {
        return fail(EROFS);
    }

    int index = -1;
    taskENTER_CRITICAL();
    for (int i = 0; i < MAX_FILES && index < 0; ++i) {
        if (!s_in_use[i]) {
            s_in_use[i] = true;
            index = i;
        }
    }
    taskEXIT_CRITICAL();
    if (index < 0) {
        return fail(ENFILE);
    }

    FRESULT result = f_open(&s_files[index], path, FA_READ);
    if (result != FR_OK) {
        s_in_use[index] = false;
        return fail((result == FR_NO_FILE || result == FR_NO_PATH) ? ENOENT : EIO);
    }
    return index + FIRST_FILE;
}

int _close(int fd) {
    FIL *file = file_for(fd);
    if (!file) {
        return fail(EBADF);
    }
    (void)f_close(file);
    s_in_use[fd - FIRST_FILE] = false;
    return 0;
}

int _read(int fd, char *buffer, int length) {
    FIL *file = file_for(fd);
    if (!file) {
        return fail(EBADF);
    }
    UINT count = 0u;
    if (f_read(file, buffer, (UINT)length, &count) != FR_OK) {
        return fail(EIO);
    }
    return (int)count;
}

off_t _lseek(int fd, off_t offset, int whence) {
    FIL *file = file_for(fd);
    if (!file) {
        return fail(EBADF);
    }
    off_t base = 0;
    if (whence == SEEK_CUR) {
        base = (off_t)f_tell(file);
    } else if (whence == SEEK_END) {
        base = (off_t)f_size(file);
    }
    if (base + offset < 0) {
        return fail(EINVAL);
    }
    if (f_lseek(file, (FSIZE_t)(base + offset)) != FR_OK) {
        return fail(EIO);
    }
    return (off_t)f_tell(file);
}

int _fstat(int fd, struct stat *info) {
    memset(info, 0, sizeof(*info));
    if (fd >= 0 && fd < FIRST_FILE) {
        info->st_mode = S_IFCHR;
        return 0;
    }
    FIL *file = file_for(fd);
    if (!file) {
        return fail(EBADF);
    }
    info->st_mode = S_IFREG;
    info->st_size = (off_t)f_size(file);
    info->st_blksize = FILE_BLOCK;
    return 0;
}

int _isatty(int fd) {
    return fd >= 0 && fd < FIRST_FILE;
}

/* newlib has no opendir(), so folders are read through FatFs directly. */
bool FileSystem_ListFolder(const char *path,
                           bool (*visit)(void *context, const FileSystemEntry *entry),
                           void *context) {
    DIR folder;
    if (f_opendir(&folder, path) != FR_OK) {
        return false;
    }
    bool more = true;
    FILINFO info;
    while (more && (more = f_readdir(&folder, &info) == FR_OK) && info.fname[0] != '\0') {
        if (info.fname[0] == '.' || (info.fattrib & (AM_HID | AM_SYS))) {
            continue;
        }
        FileSystemEntry entry = {
            .name = info.fname,
            .is_folder = (info.fattrib & AM_DIR) != 0u,
            .size = (uint32_t)info.fsize,
            .modified = ((uint32_t)info.fdate << 16) | info.ftime,
        };
        more = visit(context, &entry);
    }
    (void)f_closedir(&folder);
    return more;
}

/* printf() goes to the SWO pin when a debugger is listening, else nowhere. */
int _write(int fd, const char *data, int length) {
    if (fd != STDOUT_FILENO && fd != STDERR_FILENO) {
        return fail(EROFS);
    }
    for (int i = 0; i < length; ++i) {
        (void)ITM_SendChar((uint32_t)(uint8_t)data[i]);
    }
    return length;
}

int _getpid(void) {
    return 1;
}

int _kill(int pid, int signal) {
    (void)pid;
    (void)signal;
    return fail(EINVAL);
}

void _exit(int status) {
    (void)status;
    Board_Fault();
}
