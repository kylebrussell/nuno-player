#ifndef DOCK_OFFSETS_H
#define DOCK_OFFSETS_H

#include "mmc.h"

/* Every drive model reads audio a fixed number of samples too early or too late.
 * False if the model is not in the list; its rips are still complete and free of
 * errors, just shifted by a few hundredths of a second at most. */
bool Offset_Find(const DriveIdentity *drive, int32_t *samples);

#endif /* DOCK_OFFSETS_H */
