#ifndef NUNO_LATIN_H
#define NUNO_LATIN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * UTF-8 text in the Latin alphabet: reading it, taking accented letters apart
 * and putting them together, and comparing names the way people file them.
 */

typedef enum {
    LATIN_NO_ACCENT = 0,
    LATIN_GRAVE,
    LATIN_ACUTE,
    LATIN_CIRCUMFLEX,
    LATIN_TILDE,
    LATIN_DIAERESIS,
    LATIN_RING,
    LATIN_CARON,
    LATIN_BREVE,
    LATIN_MACRON,
    LATIN_DOT,
    LATIN_DOUBLE_ACUTE,
    LATIN_CEDILLA, /* from here on, below the letter */
    LATIN_OGONEK,
    LATIN_COMMA_BELOW,
    LATIN_APOSTROPHE, /* beside it, as in the Czech d and t */
    LATIN_ACCENTS
} LatinAccent;

/* The next character, or 0 at the end. Moves `text` on. A byte that is not valid
 * UTF-8 is taken as a character by itself. */
uint32_t Latin_Next(const char **text);
bool Latin_IsUtf8(const char *text);
/* Writes up to 3 bytes and returns how many. Characters above U+FFFF give 0. */
size_t Latin_Encode(uint32_t character, char *out);

/* The letter without its accent, or the character itself. `accent` may be NULL. */
uint32_t Latin_Split(uint32_t character, LatinAccent *accent);
/* A letter and a combining mark (U+0300...) as one character, or 0. */
uint32_t Latin_Join(uint32_t letter, uint32_t mark);
/* Plain ASCII standing for a character that differs from it only in style, such
 * as a curly quote. NULL if it is not one of those. */
const char *Latin_Plain(uint32_t character);

/* Order ignoring case and accents. */
int Latin_Compare(const char *a, const char *b);
/* The capital letter A to Z that a name comes under, or 0. */
char Latin_FiledUnder(const char *name);

#endif /* NUNO_LATIN_H */
