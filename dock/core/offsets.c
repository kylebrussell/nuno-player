#include "offsets.h"

#include <string.h>

/* From the list that AccurateRip's users keep: accuraterip.com/driveoffsets.htm.
 * Slim drives that fit the dock. */
static const struct {
    const char *number;  /* makers put different words in front of it */
    int16_t samples;
} KNOWN[] = {
    { "GS40N", 6 },   { "GA50N", 6 },   { "GT50N", 103 }, { "GTA0N", 102 },
    { "GTB0N", 102 }, { "GTC0N", 102 }, { "GTC2N", 6 },   { "GU90N", 102 },
    { "GUA0N", 6 },   { "GUB0N", 102 }, { "GUC0N", 6 },   { "GUD0N", 102 },
    { "GUD1N", 6 },   { "GUE1N", 6 },   { "UJ8A7", 102 }, { "UJ8E2", 103 },
    { "UJ8C7", 103 }, { "SU-208", 6 },  { "DU8A5SH", 6 }, { "DU8AESH", 6 },
    { "DS8A9SH", 6 },
};

bool Offset_Find(const DriveIdentity *drive, int32_t *samples) {
    for (size_t i = 0; i < sizeof(KNOWN) / sizeof(KNOWN[0]); i++) {
        if (strstr(drive->model, KNOWN[i].number)) {
            *samples = KNOWN[i].samples;
            return true;
        }
    }
    *samples = 0;
    return false;
}
