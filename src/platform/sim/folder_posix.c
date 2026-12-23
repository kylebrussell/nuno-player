#include "nuno/filesystem.h"

#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#include <sys/stat.h>

bool FileSystem_ListFolder(const char *path,
                           bool (*visit)(void *context, const FileSystemEntry *entry),
                           void *context) {
    DIR *folder = opendir(path);
    if (!folder) {
        return false;
    }
    bool more = true;
    struct dirent *item;
    while (more && (item = readdir(folder)) != NULL) {
        char full[PATH_MAX];
        struct stat info;
        if (item->d_name[0] == '.' ||
            snprintf(full, sizeof(full), "%s/%s", path, item->d_name) >= (int)sizeof(full) ||
            stat(full, &info) != 0) {
            continue;
        }
        FileSystemEntry entry = {
            .name = item->d_name,
            .is_folder = S_ISDIR(info.st_mode),
            .size = (uint32_t)info.st_size,
            .modified = (uint32_t)info.st_mtime,
        };
        more = visit(context, &entry);
    }
    (void)closedir(folder);
    return more;
}
