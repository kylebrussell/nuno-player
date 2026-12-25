#include "posix_files.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

struct DockFile {
    FILE *stream;
    PosixCard *card;
};

static void place(const PosixCard *card, const char *path, char out[2048]) {
    snprintf(out, 2048, "%s%s", card->root, path);
}

static DockFile *open_as(PosixCard *card, const char *path, const char *mode) {
    char full[2048];
    place(card, path, full);
    FILE *stream = card->broken && mode[0] != 'r' ? NULL : fopen(full, mode);
    if (!stream) {
        return NULL;
    }
    DockFile *file = malloc(sizeof(*file));
    *file = (DockFile){ stream, card };
    return file;
}

static DockFile *open_file(void *context, const char *path, bool write) {
    return open_as(context, path, write ? "wb" : "rb");
}

static DockFile *edit_file(void *context, const char *path) {
    return open_as(context, path, "r+b");
}

static bool read_file(DockFile *file, void *data, size_t size, size_t *got) {
    *got = fread(data, 1, size, file->stream);
    return !ferror(file->stream);
}

static bool write_file(DockFile *file, const void *data, size_t size) {
    if (file->card->writes_left > 0u && --file->card->writes_left == 0u) {
        file->card->broken = true;
    }
    return !file->card->broken && fwrite(data, 1, size, file->stream) == size;
}

static bool seek_file(DockFile *file, uint64_t position) {
    return fseeko(file->stream, (off_t)position, SEEK_SET) == 0;
}

static bool sync_file(DockFile *file) {
    return fflush(file->stream) == 0 && !file->card->broken;
}

static uint64_t size_of(DockFile *file) {
    struct stat info;
    return fflush(file->stream) == 0 && fstat(fileno(file->stream), &info) == 0 ? (uint64_t)info.st_size : 0u;
}

static bool close_file(DockFile *file) {
    bool ok = fclose(file->stream) == 0 && !file->card->broken;
    free(file);
    return ok;
}

static FileStatus look(void *context, const char *path) {
    char full[2048];
    struct stat info;
    place(context, path, full);
    return lstat(full, &info) == 0 ? FILE_PRESENT : errno == ENOENT || errno == ENOTDIR ? FILE_MISSING : FILE_UNKNOWN;
}

static int not_dots(const struct dirent *entry) {
    return strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0;
}

static FileStatus list(void *context, const char *folder, unsigned index, char *name, size_t room) {
    char full[2048];
    struct dirent **entries;
    place(context, folder, full);
    int count = scandir(full, &entries, not_dots, alphasort);
    if (count < 0) {
        return errno == ENOENT || errno == ENOTDIR ? FILE_MISSING : FILE_UNKNOWN;
    }
    FileStatus status = index < (unsigned)count ? FILE_PRESENT : FILE_MISSING;
    if (status == FILE_PRESENT && (size_t)snprintf(name, room, "%s", entries[index]->d_name) >= room) {
        status = FILE_UNKNOWN;
    }
    while (count > 0) free(entries[--count]);
    free(entries);
    return status;
}

static FileRelation compare(void *context, const char *a, const char *b) {
    char full[2][2048];
    struct stat info[2];
    place(context, a, full[0]);
    place(context, b, full[1]);
    if (stat(full[0], &info[0]) != 0 || stat(full[1], &info[1]) != 0) return FILES_UNKNOWN;
    return info[0].st_ino == info[1].st_ino && info[0].st_dev == info[1].st_dev ? FILES_SAME : FILES_DISTINCT;
}

static bool make_folder(void *context, const char *path) {
    char full[2048];
    PosixCard *card = context;
    place(card, path, full);
    return !card->broken && (mkdir(full, 0777) == 0 || errno == EEXIST);
}

static MoveResult move(void *context, const char *from, const char *to) {
    char a[2048], b[2048];
    PosixCard *card = context;
    FileStatus here = look(context, from), there = look(context, to);
    if (here == FILE_UNKNOWN || there == FILE_UNKNOWN) return MOVE_FAILED;
    if (here == FILE_MISSING) return there == FILE_PRESENT ? MOVE_DONE : MOVE_GONE;
    if (there == FILE_PRESENT) return MOVE_TAKEN; /* a rename here is one step */
    place(card, from, a);
    place(card, to, b);
    return !card->broken && rename(a, b) == 0 ? MOVE_DONE : MOVE_FAILED;
}

static void remove_file(void *context, const char *path) {
    char full[2048];
    place(context, path, full);
    (void)remove(full);
}

static void remove_folder(void *context, const char *path) {
    char full[2048];
    place(context, path, full);
    (void)rmdir(full);
}

static bool free_bytes(void *context, uint64_t *bytes) {
    const PosixCard *card = context;
    *bytes = card->free_bytes ? card->free_bytes : UINT64_MAX;
    return true;
}

DockFiles PosixFiles(PosixCard *card) {
    return (DockFiles){
        .context = card, .open = open_file, .read = read_file, .write = write_file, .seek = seek_file, .size = size_of,
        .sync = sync_file, .close = close_file, .edit = edit_file, .look = look, .list = list,
        .compare = compare, .make_folder = make_folder, .move = move, .remove = remove_file, .remove_folder = remove_folder, .free_bytes = free_bytes,
    };
}
