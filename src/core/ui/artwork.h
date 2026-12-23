#ifndef NUNO_ARTWORK_H
#define NUNO_ARTWORK_H

#include "nuno/display.h"

#include <stdbool.h>
#include <stddef.h>

/*
 * Album covers, from inside the music files or from a picture next to them.
 *
 * Whoever draws a frame just asks for the covers it wants, most wanted first. A
 * cover that is not in memory is drawn as a plain one for now, and loaded by a
 * worker in the background: that can take a good part of a second.
 */

#define ARTWORK_SIZE       112 /* pixels each way */
#define ARTWORK_LARGE_SIZE 220

typedef enum {
    ARTWORK_LOADING,
    ARTWORK_READY,
    ARTWORK_NONE, /* the album has no cover */
} ArtworkState;

typedef struct {
    ArtworkState state;
    DisplayImage image; /* if ready; may be used until Artwork_EndFrame() */
} Artwork;

/* The cover of a song's album. The large one takes the place of several others. */
Artwork Artwork_Get(size_t song);
Artwork Artwork_GetLarge(size_t song);
/* Call after each frame. Picks what to load next. */
void Artwork_EndFrame(void);
/* True once after a cover has arrived that the screen may be waiting for. */
bool Artwork_TakeNews(void);

/* Forget all covers, and wait until no file is being read. Before the catalog
 * changes or the card goes away. */
void Artwork_Stop(void);
bool Artwork_IsBusy(void);

/* The worker's side. `wake` is called when there is something to do;
 * Artwork_Work() then does it, and may take long. */
void Artwork_SetWake(void (*wake)(void));
bool Artwork_Work(void); /* false if there was nothing */

#endif /* NUNO_ARTWORK_H */
