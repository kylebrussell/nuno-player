#ifndef DOCK_ALBUM_H
#define DOCK_ALBUM_H

#include "toc.h"

/* What a disc and its tracks are called, and where that was found. */

#define NAME_ROOM 128u   /* bytes of UTF-8, with the final zero */
#define PATH_ROOM 320u

typedef enum { NAMES_NONE, NAMES_CD_TEXT, NAMES_DATABASE, NAMES_USER } NamesSource;

typedef struct {
    NamesSource source;
    char title[NAME_ROOM], artist[NAME_ROOM], genre[NAME_ROOM];
    uint16_t year;             /* 0 = unknown */
    uint8_t disc, discs;       /* 0 = unknown */
    struct {
        char title[NAME_ROOM];
        char artist[NAME_ROOM]; /* only if it differs from the album's */
    } track[TOC_MAX_TRACKS];   /* in the order of the disc's tracks */
} Album;

/* Copies whole UTF-8 characters only, and leaves out control characters. */
void Name_Copy(char *out, size_t room, const char *in, size_t size);

/* Reads the packs that Mmc_ReadCdText() returned. False if they name nothing. */
bool Album_FromCdText(Album *album, const Toc *toc, const uint8_t *text, size_t size);
/* Placeholder names for an unknown disc. */
void Album_FromNothing(Album *album, const Toc *toc, const DiscIds *ids);
/* Fills any gaps, so that every name has something in it. */
void Album_Complete(Album *album, const Toc *toc);

/* A folder for the disc, such as "/Music/Artist/Album", safe on FAT and Windows. In a set, the later
 * ones are "Album (Disc 2)" and so on: the player goes by the tags and shows one album.
 * `copy` > 1 adds a number to keep two different discs apart. */
void Album_Folder(const Album *album, unsigned copy, char out[PATH_ROOM]);
/* "03 Title.flac", or "2-03 Title.flac" in a set. `index` counts from 0. */
void Album_FileName(const Album *album, const Toc *toc, unsigned index, char out[PATH_ROOM]);

#endif /* DOCK_ALBUM_H */
