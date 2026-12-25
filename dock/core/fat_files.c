#include "fat_files.h"

#include "ff.h"
#include "diskio.h"
#include "two_names.h"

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

static FileStatus found(FRESULT result) {
    return result == FR_OK ? FILE_PRESENT : result == FR_NO_FILE || result == FR_NO_PATH ? FILE_MISSING : FILE_UNKNOWN;
}

static FileStatus look(void *context, const char *path) {
    (void)context;
    return found(f_stat(path, NULL));
}

static FileStatus list(void *context, const char *folder, unsigned index, char *name, size_t room) {
    (void)context;
    static DIR dir;
    static FILINFO info;
    FRESULT result = f_opendir(&dir, folder);
    if (result != FR_OK) return found(result);
    do {
        result = f_readdir(&dir, &info);
    } while (result == FR_OK && info.fname[0] && index-- > 0u);
    if (f_closedir(&dir) != FR_OK || result != FR_OK || strlen(info.fname) >= room) return FILE_UNKNOWN;
    strcpy(name, info.fname);
    return name[0] ? FILE_PRESENT : FILE_MISSING;
}

static FileRelation compare(void *context, const char *a, const char *b) {
    (void)context;
    DWORD one, two;
    if (f_start(a, &one) != FR_OK || f_start(b, &two) != FR_OK) return FILES_UNKNOWN;
    return one && one == two ? FILES_SAME : FILES_DISTINCT; /* empty files start nowhere */
}

static bool make_folder(void *context, const char *path) {
    (void)context;
    FRESULT result = f_mkdir(path);
    return result == FR_OK || result == FR_EXIST;
}

static MoveResult move(void *context, const char *from, const char *to) {
    FileStatus here = look(context, from), there = look(context, to);
    if (here == FILE_UNKNOWN || there == FILE_UNKNOWN) return MOVE_FAILED;
    if (here == FILE_MISSING) return there == FILE_PRESENT ? MOVE_DONE : MOVE_GONE;
    if (there == FILE_MISSING) return f_rename(from, to) == FR_OK ? MOVE_DONE : MOVE_FAILED;
    FileRelation relation = compare(context, from, to);
    if (relation != FILES_SAME) return relation == FILES_DISTINCT ? MOVE_TAKEN : MOVE_FAILED;
    FRESULT result = f_forget(from, to); /* two entries after a cut, or just two spellings of one */
    return result == FR_OK ? MOVE_DONE : result == FR_EXIST ? MOVE_TAKEN : MOVE_FAILED;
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

static bool free_bytes(void *context, uint64_t *bytes) {
    (void)context;
    DWORD clusters = 0;
    FATFS *volume = NULL;
    if (f_getfree("", &clusters, &volume) != FR_OK) return false;
    *bytes = (uint64_t)clusters * volume->csize * CARD_SECTOR;
    return true;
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
        .edit = edit_file, .look = look, .list = list, .compare = compare,
        .make_folder = make_folder, .move = move, .remove = remove_file,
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
