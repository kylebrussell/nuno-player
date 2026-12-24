#include "posix_files.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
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

static bool exists(void *context, const char *path) {
    char full[2048];
    struct stat info;
    place(context, path, full);
    return stat(full, &info) == 0;
}

static FileStatus identify(void *context, const char *path, uint64_t *id) {
    char full[2048];
    struct stat info;
    if (id) *id = 0u;
    place(context, path, full);
    if (lstat(full, &info) != 0) {
        return errno == ENOENT || errno == ENOTDIR ? FILE_MISSING : FILE_UNKNOWN;
    }
    if (id && S_ISREG(info.st_mode) && info.st_size > 0) {
        *id = info.st_ino;
    }
    return FILE_PRESENT;
}

static bool detach(void *context, const char *path) {
    (void)context, (void)path;
    return true; /* a rename here is one step, so no two names share their data */
}

static bool make_folder(void *context, const char *path) {
    char full[2048];
    PosixCard *card = context;
    place(card, path, full);
    return !card->broken && (mkdir(full, 0777) == 0 || errno == EEXIST);
}

static bool rename_file(void *context, const char *from, const char *to, bool replace) {
    char a[2048], b[2048];
    PosixCard *card = context;
    place(card, from, a);
    place(card, to, b);
    struct stat info;
    return !card->broken && (replace || (lstat(b, &info) != 0 && errno == ENOENT)) && rename(a, b) == 0;
}

static FileRelation compare(void *context, const char *a, const char *b) {
    char full[2][2048];
    struct stat info[2];
    place(context, a, full[0]);
    place(context, b, full[1]);
    if (stat(full[0], &info[0]) != 0 || stat(full[1], &info[1]) != 0) return FILES_UNKNOWN;
    return info[0].st_ino == info[1].st_ino && info[0].st_dev == info[1].st_dev ? FILES_SAME : FILES_DISTINCT;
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

static uint64_t free_bytes(void *context) {
    const PosixCard *card = context;
    return card->free_bytes ? card->free_bytes : UINT64_MAX;
}

DockFiles PosixFiles(PosixCard *card) {
    return (DockFiles){
        .context = card, .open = open_file, .read = read_file, .write = write_file, .seek = seek_file, .size = size_of,
        .sync = sync_file, .close = close_file, .edit = edit_file, .exists = exists, .identify = identify, .detach = detach,
        .make_folder = make_folder, .rename = rename_file,
        .compare = compare, .remove = remove_file, .remove_folder = remove_folder, .free_bytes = free_bytes,
    };
}
