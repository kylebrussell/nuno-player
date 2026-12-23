#include "nuno/storage.h"

#include "platform/sim/storage_file.h"

#include <stdio.h>
#include <string.h>

/* One small file for each place, in a folder chosen by the simulator. */

static char s_folder[512];

void StorageFile_SetFolder(const char *folder) {
    snprintf(s_folder, sizeof(s_folder), "%s", folder ? folder : "");
}

static bool file_name(char *path, size_t size, StoragePlace place, const char *suffix) {
    return s_folder[0] != '\0' &&
           snprintf(path, size, "%s/nuno-%d.bin%s", s_folder, (int)place, suffix) < (int)size;
}

bool Storage_Load(StoragePlace place, void *data, size_t size) {
    char path[600], extra;
    FILE *file = file_name(path, sizeof(path), place, "") ? fopen(path, "rb") : NULL;
    if (!file) {
        return false;
    }
    unsigned char saved[STORAGE_MAX_BYTES];
    bool ok = size <= sizeof(saved) && fread(saved, 1u, size, file) == size &&
              fread(&extra, 1u, 1u, file) == 0u;
    fclose(file);
    if (ok) {
        memcpy(data, saved, size);
    }
    return ok;
}

bool Storage_Save(StoragePlace place, const void *data, size_t size) {
    char path[600], partial[600];
    if (!file_name(path, sizeof(path), place, "") || !file_name(partial, sizeof(partial), place, ".new")) {
        return false;
    }
    FILE *file = fopen(partial, "wb");
    if (!file) {
        return false;
    }
    bool ok = fwrite(data, 1u, size, file) == size;
    ok = (fclose(file) == 0) && ok;
    return ok && rename(partial, path) == 0;
}
