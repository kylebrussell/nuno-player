#include "update.h"

#include "checksum.h"

#include <string.h>

#define TRAILER   16u
#define SMALLEST  1024u
#define RAM_START 0x20000000u
/* STM32U5A5xx_FLASH.ld places _estack just beyond the 2496 KiB of contiguous
 * SRAM. SRAM4 lives separately at 0x28000000. */
#define RAM_END   (RAM_START + 2496u * 1024u)
#define ROM_START 0x08000000u

typedef struct {
    uint32_t magic, size, version, checksum;
} Trailer; /* little-endian, as this processor is */

_Static_assert(sizeof(Trailer) == TRAILER, "as pack_firmware.py writes it");

/* An image starts with its stack and the address where it begins. */
static bool can_start(const uint8_t *image, uint32_t size) {
    uint32_t vectors[2];
    memcpy(vectors, image, sizeof(vectors));
    return vectors[0] > RAM_START && vectors[0] <= RAM_END && (vectors[0] & 3u) == 0u &&
           (vectors[1] & 1u) != 0u && vectors[1] > ROM_START && vectors[1] < ROM_START + size;
}

static UpdateResult copy(DockFile *file, const DockFiles *files, const UpdateFlash *flash, uint32_t size) {
    static _Alignas(4) uint8_t block[UPDATE_BLOCK * 16u];
    if (!files->seek(file, 0u) || !flash->erase(flash->context, size)) {
        return UPDATE_FAILED;
    }
    for (uint32_t at = 0; at < size;) {
        size_t want = size - at < sizeof(block) ? size - at : sizeof(block), got = 0;
        memset(block, 0xFF, sizeof(block));
        if (!files->read(file, block, want, &got) || got != want) {
            return UPDATE_FAILED;
        }
        for (uint32_t i = 0; i < want; i += UPDATE_BLOCK) {
            if (!flash->write(flash->context, at + i, block + i)) {
                return UPDATE_FAILED;
            }
        }
        at += (uint32_t)want;
    }
    return UPDATE_INSTALLED;
}

static UpdateResult install(DockFile *file, const DockFiles *files, const UpdateFlash *flash) {
    static _Alignas(4) uint8_t part[2048];
    uint64_t length = files->size(file);
    size_t got = 0;
    Trailer trailer;
    if (length < SMALLEST + TRAILER || length > flash->capacity) {
        return UPDATE_BAD_FILE;
    }
    if (!files->seek(file, length - TRAILER) || !files->read(file, &trailer, TRAILER, &got) || got != TRAILER) {
        return UPDATE_FAILED;
    }
    if (trailer.magic != UPDATE_MAGIC || trailer.size != length - TRAILER) {
        return UPDATE_BAD_FILE;
    }

    /* All of the file, before anything is erased. */
    uint32_t sum = 0;
    if (!files->seek(file, 0u)) {
        return UPDATE_FAILED;
    }
    for (uint32_t at = 0; at < trailer.size; at += (uint32_t)got) {
        size_t want = trailer.size - at < sizeof(part) ? trailer.size - at : sizeof(part);
        if (!files->read(file, part, want, &got) || got != want) {
            return UPDATE_FAILED;
        }
        if (at == 0u && !can_start(part, trailer.size)) {
            return UPDATE_BAD_FILE;
        }
        sum = Crc32(sum, part, want);
    }
    if (sum != trailer.checksum) {
        return UPDATE_BAD_FILE;
    }
    if (Crc32(0u, flash->running, trailer.size) == sum) {
        return UPDATE_SAME;
    }
    UpdateResult result = copy(file, files, flash, trailer.size);
    if (result == UPDATE_INSTALLED && Crc32(0u, flash->spare, trailer.size) != sum) {
        result = UPDATE_FAILED;
    }
    return result;
}

UpdateResult Update_Install(const DockFiles *files, const UpdateFlash *flash) {
    FileStatus status = files->look(files->context, UPDATE_PATH);
    if (status != FILE_PRESENT) return status == FILE_MISSING ? UPDATE_NONE : UPDATE_FAILED;
    DockFile *file = files->open(files->context, UPDATE_PATH, false);
    if (!file) return UPDATE_FAILED;
    UpdateResult result = install(file, files, flash);
    (void)files->close(file);
    if (result == UPDATE_BAD_FILE) {
        /* After a cut the two names can still share the same clusters. Let move finish
         * that rename before considering removal of a different, older bad image. */
        MoveResult moved = files->move(files->context, UPDATE_PATH, UPDATE_PATH ".bad");
        if (moved == MOVE_TAKEN) {
            files->remove(files->context, UPDATE_PATH ".bad");
            moved = files->move(files->context, UPDATE_PATH, UPDATE_PATH ".bad");
        }
        if (moved != MOVE_DONE) return UPDATE_FAILED;
    } else if (result != UPDATE_FAILED) {
        files->remove(files->context, UPDATE_PATH);
    }
    return result;
}
