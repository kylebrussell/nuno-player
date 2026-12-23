#ifndef DOCK_NAMES_DB_H
#define DOCK_NAMES_DB_H

#include "album.h"
#include "files.h"

/*
 * The disc names on the player's card, written by dock/tools. All numbers are
 * little-endian.
 *
 *   header   "NUNONAME", version, discs, year*10000+month*100+day of its making,
 *            and three zeroes: 8 + 6 x 4 bytes
 *   fan      65537 x 4 bytes: discs whose key starts below each 16-bit number
 *   index    16 bytes a disc, in order of the key: the first 10 bytes of the disc
 *            id's SHA-1, then a 6-byte position in the file
 *   records  size (2), year (2), disc, discs, tracks, flags, then strings that end
 *            with a zero: album artist, album, genre, and for each track its title
 *            and, if flags has bit 0, its artist (empty = the album's)
 */

#define NAMES_DB_PATH    "/.nuno/names.db"
#define NAMES_DB_VERSION 1u

/* False if the file is missing or damaged, or does not know the disc. */
bool NamesDb_Find(const DockFiles *files, const DiscIds *ids, const Toc *toc, Album *album);

#endif /* DOCK_NAMES_DB_H */
