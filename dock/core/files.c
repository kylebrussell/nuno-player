#include "files.h"

#include "album.h"

#include <string.h>

bool Files_MakeWayFor(const DockFiles *files, const char *path) {
    char folder[PATH_ROOM];
    size_t length = strlen(path);
    if (length >= sizeof(folder)) {
        return false;
    }
    for (size_t i = 1; i < length; i++) {
        if (path[i] == '/') {
            memcpy(folder, path, i);
            folder[i] = '\0';
            if (!files->make_folder(files->context, folder)) {
                return false;
            }
        }
    }
    return true;
}
