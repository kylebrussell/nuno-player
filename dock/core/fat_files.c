#include "fat_files.h"

#include "ff.h"
#include "diskio.h"

#include <string.h>

struct DockFile {
    FIL fil;
    bool open;
};

static FATFS s_volume;
static DockFile s_file[2];
static CardDrive *s_drive;

/* --- What FatFs asks of a disk ---------------------------------------- */

DSTATUS disk_status(BYTE disk) {
    return disk == 0u && s_drive ? 0u : STA_NOINIT;
}

DSTATUS disk_initialize(BYTE disk) {
    return disk_status(disk);
}

DRESULT disk_read(BYTE disk, BYTE *data, LBA_t sector, UINT count) {
    return disk_status(disk) ? RES_NOTRDY : CardDrive_Read(s_drive, (uint32_t)sector, count, data) ? RES_OK : RES_ERROR;
}

DRESULT disk_write(BYTE disk, const BYTE *data, LBA_t sector, UINT count) {
    return disk_status(disk) ? RES_NOTRDY : CardDrive_Write(s_drive, (uint32_t)sector, count, data) ? RES_OK : RES_ERROR;
}

DRESULT disk_ioctl(BYTE disk, BYTE command, void *answer) {
    if (disk_status(disk)) {
        return RES_NOTRDY;
    }
    switch (command) {
        case CTRL_SYNC:
            return CardDrive_Flush(s_drive) ? RES_OK : RES_ERROR;
        case GET_SECTOR_COUNT:
            *(LBA_t *)answer = s_drive->sectors;
            return RES_OK;
        case GET_BLOCK_SIZE:
            *(DWORD *)answer = 1u;
            return RES_OK;
        default:
            return RES_PARERR;
    }
}

/* --- Files ------------------------------------------------------------ */

static DockFile *open_with(const char *path, BYTE mode) {
    for (unsigned i = 0; i < 2u; i++) {
        if (!s_file[i].open) {
            s_file[i].open = f_open(&s_file[i].fil, path, mode) == FR_OK;
            return s_file[i].open ? &s_file[i] : NULL;
        }
    }
    return NULL;
}

static DockFile *open_file(void *context, const char *path, bool write) {
    (void)context;
    return open_with(path, write ? FA_WRITE | FA_READ | FA_CREATE_ALWAYS : FA_READ);
}

static DockFile *edit_file(void *context, const char *path) {
    (void)context;
    return open_with(path, FA_WRITE | FA_READ | FA_OPEN_EXISTING);
}

static bool read_file(DockFile *file, void *data, size_t size, size_t *got) {
    UINT count = 0;
    bool ok = f_read(&file->fil, data, (UINT)size, &count) == FR_OK;
    *got = count;
    return ok;
}

static bool write_file(DockFile *file, const void *data, size_t size) {
    UINT count = 0;
    return f_write(&file->fil, data, (UINT)size, &count) == FR_OK && count == size;
}

static bool sync_file(DockFile *file) {
    return f_sync(&file->fil) == FR_OK;
}

static bool seek_file(DockFile *file, uint64_t position) {
    return f_lseek(&file->fil, (FSIZE_t)position) == FR_OK && f_tell(&file->fil) == position;
}

static uint64_t size_of(DockFile *file) {
    return f_size(&file->fil);
}

static bool close_file(DockFile *file) {
    file->open = false;
    return f_close(&file->fil) == FR_OK;
}

static bool exists(void *context, const char *path) {
    (void)context;
    return f_stat(path, NULL) == FR_OK;
}

static FileStatus identify(void *context, const char *path, uint64_t *id) {
    if (id) *id = 0u;
    FILINFO info;
    FRESULT result = f_stat(path, id ? &info : NULL);
    if (result == FR_NO_FILE || result == FR_NO_PATH) return FILE_MISSING;
    if (result != FR_OK) return FILE_UNKNOWN;
    if (!id || (info.fattrib & AM_DIR) || !info.fsize) return FILE_PRESENT;

    /* FatFs exposes the first cluster on the open file. A rename keeps it,
     * even when another file used to have the destination's name. */
    DockFile *file = open_file(context, path, false);
    if (!file) return FILE_UNKNOWN;
    DWORD cluster = file->fil.obj.sclust;
    if (!close_file(file) || cluster < 2u) return FILE_UNKNOWN;
    *id = cluster;
    return FILE_PRESENT;
}

static bool detach(void *context, const char *path) {
    DockFile *file = edit_file(context, path);
    if (!file) return false;
    file->fil.obj.sclust = 0u;
    file->fil.obj.objsize = 0u;
    file->fil.obj.stat = 0u;
    bool ok = write_file(file, "", 0u); /* marks the entry as changed, so that closing saves it */
    return close_file(file) && ok;
}

static bool make_folder(void *context, const char *path) {
    (void)context;
    FRESULT result = f_mkdir(path);
    return result == FR_OK || result == FR_EXIST;
}

static bool rename_file(void *context, const char *from, const char *to, bool replace) {
    FRESULT result = f_rename(from, to);
    if (replace && result == FR_EXIST) {
        uint64_t here, there;
        if (identify(context, from, &here) != FILE_PRESENT || identify(context, to, &there) != FILE_PRESENT) return false;
        if (here && here == there) {
            /* The card was unplugged while this file had both names. Only the old name has to go:
             * removing either in the usual way would free the data of both. */
            return detach(context, from) && f_unlink(from) == FR_OK;
        }
        result = f_unlink(to) == FR_OK ? f_rename(from, to) : FR_DENIED;
    }
    return result == FR_OK;
}

static FileRelation compare(void *context, const char *a, const char *b) {
    DockFile *one = open_file(context, a, false), *two = open_file(context, b, false);
    /* Where a file starts is what tells it from others. Empty ones start nowhere. */
    FileRelation result = FILES_UNKNOWN;
    if (one && two && one->fil.obj.sclust && two->fil.obj.sclust) {
        result = one->fil.obj.sclust == two->fil.obj.sclust ? FILES_SAME : FILES_DISTINCT;
    }
    if (one) (void)close_file(one);
    if (two) (void)close_file(two);
    return result;
}

static void remove_file(void *context, const char *path) {
    (void)context;
    (void)f_unlink(path);
}

static void remove_folder(void *context, const char *path) {
    (void)context;
    FILINFO info;
    if (f_stat(path, &info) == FR_OK && (info.fattrib & AM_DIR)) {
        (void)f_unlink(path); /* FatFs refuses a nonempty directory */
    }
}

static uint64_t free_bytes(void *context) {
    (void)context;
    DWORD clusters = 0;
    FATFS *volume = NULL;
    /* 0 when the card does not answer, so that nothing is started on it. */
    return f_getfree("", &clusters, &volume) == FR_OK ? (uint64_t)clusters * volume->csize * CARD_SECTOR : 0u;
}

void FatFiles_Use(CardDrive *drive) {
    s_drive = drive;
}

bool FatFiles_Mount(CardDrive *drive, DockFiles *files) {
    s_drive = drive;
    memset(s_file, 0, sizeof(s_file));
    if (f_mount(&s_volume, "", 1) != FR_OK) {
        s_drive = NULL;
        return false;
    }
    *files = (DockFiles){
        .open = open_file, .read = read_file, .write = write_file, .sync = sync_file,
        .seek = seek_file, .size = size_of, .close = close_file,
        .edit = edit_file, .exists = exists, .identify = identify, .detach = detach,
        .make_folder = make_folder,
        .rename = rename_file, .compare = compare, .remove = remove_file,
        .remove_folder = remove_folder, .free_bytes = free_bytes,
    };
    return true;
}

bool FatFiles_Unmount(void) {
    bool ok = s_drive && CardDrive_Flush(s_drive);
    (void)f_unmount("");
    s_drive = NULL;
    return ok;
}
