#include "nuno/latin.h"

typedef struct {
    uint16_t character;
    char letter;
    uint8_t accent;
} Accented;

/* Every letter here that is a plain one with an accent, in order. */
static const Accented kAccented[] = {
    { 0x00C0, 'A', LATIN_GRAVE },
    { 0x00C1, 'A', LATIN_ACUTE },
    { 0x00C2, 'A', LATIN_CIRCUMFLEX },
    { 0x00C3, 'A', LATIN_TILDE },
    { 0x00C4, 'A', LATIN_DIAERESIS },
    { 0x00C5, 'A', LATIN_RING },
    { 0x00C7, 'C', LATIN_CEDILLA },
    { 0x00C8, 'E', LATIN_GRAVE },
    { 0x00C9, 'E', LATIN_ACUTE },
    { 0x00CA, 'E', LATIN_CIRCUMFLEX },
    { 0x00CB, 'E', LATIN_DIAERESIS },
    { 0x00CC, 'I', LATIN_GRAVE },
    { 0x00CD, 'I', LATIN_ACUTE },
    { 0x00CE, 'I', LATIN_CIRCUMFLEX },
    { 0x00CF, 'I', LATIN_DIAERESIS },
    { 0x00D1, 'N', LATIN_TILDE },
    { 0x00D2, 'O', LATIN_GRAVE },
    { 0x00D3, 'O', LATIN_ACUTE },
    { 0x00D4, 'O', LATIN_CIRCUMFLEX },
    { 0x00D5, 'O', LATIN_TILDE },
    { 0x00D6, 'O', LATIN_DIAERESIS },
    { 0x00D9, 'U', LATIN_GRAVE },
    { 0x00DA, 'U', LATIN_ACUTE },
    { 0x00DB, 'U', LATIN_CIRCUMFLEX },
    { 0x00DC, 'U', LATIN_DIAERESIS },
    { 0x00DD, 'Y', LATIN_ACUTE },
    { 0x00E0, 'a', LATIN_GRAVE },
    { 0x00E1, 'a', LATIN_ACUTE },
    { 0x00E2, 'a', LATIN_CIRCUMFLEX },
    { 0x00E3, 'a', LATIN_TILDE },
    { 0x00E4, 'a', LATIN_DIAERESIS },
    { 0x00E5, 'a', LATIN_RING },
    { 0x00E7, 'c', LATIN_CEDILLA },
    { 0x00E8, 'e', LATIN_GRAVE },
    { 0x00E9, 'e', LATIN_ACUTE },
    { 0x00EA, 'e', LATIN_CIRCUMFLEX },
    { 0x00EB, 'e', LATIN_DIAERESIS },
    { 0x00EC, 'i', LATIN_GRAVE },
    { 0x00ED, 'i', LATIN_ACUTE },
    { 0x00EE, 'i', LATIN_CIRCUMFLEX },
    { 0x00EF, 'i', LATIN_DIAERESIS },
    { 0x00F1, 'n', LATIN_TILDE },
    { 0x00F2, 'o', LATIN_GRAVE },
    { 0x00F3, 'o', LATIN_ACUTE },
    { 0x00F4, 'o', LATIN_CIRCUMFLEX },
    { 0x00F5, 'o', LATIN_TILDE },
    { 0x00F6, 'o', LATIN_DIAERESIS },
    { 0x00F9, 'u', LATIN_GRAVE },
    { 0x00FA, 'u', LATIN_ACUTE },
    { 0x00FB, 'u', LATIN_CIRCUMFLEX },
    { 0x00FC, 'u', LATIN_DIAERESIS },
    { 0x00FD, 'y', LATIN_ACUTE },
    { 0x00FF, 'y', LATIN_DIAERESIS },
    { 0x0100, 'A', LATIN_MACRON },
    { 0x0101, 'a', LATIN_MACRON },
    { 0x0102, 'A', LATIN_BREVE },
    { 0x0103, 'a', LATIN_BREVE },
    { 0x0104, 'A', LATIN_OGONEK },
    { 0x0105, 'a', LATIN_OGONEK },
    { 0x0106, 'C', LATIN_ACUTE },
    { 0x0107, 'c', LATIN_ACUTE },
    { 0x0108, 'C', LATIN_CIRCUMFLEX },
    { 0x0109, 'c', LATIN_CIRCUMFLEX },
    { 0x010A, 'C', LATIN_DOT },
    { 0x010B, 'c', LATIN_DOT },
    { 0x010C, 'C', LATIN_CARON },
    { 0x010D, 'c', LATIN_CARON },
    { 0x010E, 'D', LATIN_CARON },
    { 0x010F, 'd', LATIN_APOSTROPHE },
    { 0x0112, 'E', LATIN_MACRON },
    { 0x0113, 'e', LATIN_MACRON },
    { 0x0114, 'E', LATIN_BREVE },
    { 0x0115, 'e', LATIN_BREVE },
    { 0x0116, 'E', LATIN_DOT },
    { 0x0117, 'e', LATIN_DOT },
    { 0x0118, 'E', LATIN_OGONEK },
    { 0x0119, 'e', LATIN_OGONEK },
    { 0x011A, 'E', LATIN_CARON },
    { 0x011B, 'e', LATIN_CARON },
    { 0x011C, 'G', LATIN_CIRCUMFLEX },
    { 0x011D, 'g', LATIN_CIRCUMFLEX },
    { 0x011E, 'G', LATIN_BREVE },
    { 0x011F, 'g', LATIN_BREVE },
    { 0x0120, 'G', LATIN_DOT },
    { 0x0121, 'g', LATIN_DOT },
    { 0x0122, 'G', LATIN_COMMA_BELOW },
    { 0x0123, 'g', LATIN_COMMA_BELOW },
    { 0x0124, 'H', LATIN_CIRCUMFLEX },
    { 0x0125, 'h', LATIN_CIRCUMFLEX },
    { 0x0128, 'I', LATIN_TILDE },
    { 0x0129, 'i', LATIN_TILDE },
    { 0x012A, 'I', LATIN_MACRON },
    { 0x012B, 'i', LATIN_MACRON },
    { 0x012C, 'I', LATIN_BREVE },
    { 0x012D, 'i', LATIN_BREVE },
    { 0x012E, 'I', LATIN_OGONEK },
    { 0x012F, 'i', LATIN_OGONEK },
    { 0x0130, 'I', LATIN_DOT },
    { 0x0134, 'J', LATIN_CIRCUMFLEX },
    { 0x0135, 'j', LATIN_CIRCUMFLEX },
    { 0x0136, 'K', LATIN_COMMA_BELOW },
    { 0x0137, 'k', LATIN_COMMA_BELOW },
    { 0x0139, 'L', LATIN_ACUTE },
    { 0x013A, 'l', LATIN_ACUTE },
    { 0x013B, 'L', LATIN_COMMA_BELOW },
    { 0x013C, 'l', LATIN_COMMA_BELOW },
    { 0x013D, 'L', LATIN_APOSTROPHE },
    { 0x013E, 'l', LATIN_APOSTROPHE },
    { 0x0143, 'N', LATIN_ACUTE },
    { 0x0144, 'n', LATIN_ACUTE },
    { 0x0145, 'N', LATIN_COMMA_BELOW },
    { 0x0146, 'n', LATIN_COMMA_BELOW },
    { 0x0147, 'N', LATIN_CARON },
    { 0x0148, 'n', LATIN_CARON },
    { 0x014C, 'O', LATIN_MACRON },
    { 0x014D, 'o', LATIN_MACRON },
    { 0x014E, 'O', LATIN_BREVE },
    { 0x014F, 'o', LATIN_BREVE },
    { 0x0150, 'O', LATIN_DOUBLE_ACUTE },
    { 0x0151, 'o', LATIN_DOUBLE_ACUTE },
    { 0x0154, 'R', LATIN_ACUTE },
    { 0x0155, 'r', LATIN_ACUTE },
    { 0x0156, 'R', LATIN_COMMA_BELOW },
    { 0x0157, 'r', LATIN_COMMA_BELOW },
    { 0x0158, 'R', LATIN_CARON },
    { 0x0159, 'r', LATIN_CARON },
    { 0x015A, 'S', LATIN_ACUTE },
    { 0x015B, 's', LATIN_ACUTE },
    { 0x015C, 'S', LATIN_CIRCUMFLEX },
    { 0x015D, 's', LATIN_CIRCUMFLEX },
    { 0x015E, 'S', LATIN_CEDILLA },
    { 0x015F, 's', LATIN_CEDILLA },
    { 0x0160, 'S', LATIN_CARON },
    { 0x0161, 's', LATIN_CARON },
    { 0x0162, 'T', LATIN_CEDILLA },
    { 0x0163, 't', LATIN_CEDILLA },
    { 0x0164, 'T', LATIN_CARON },
    { 0x0165, 't', LATIN_APOSTROPHE },
    { 0x0168, 'U', LATIN_TILDE },
    { 0x0169, 'u', LATIN_TILDE },
    { 0x016A, 'U', LATIN_MACRON },
    { 0x016B, 'u', LATIN_MACRON },
    { 0x016C, 'U', LATIN_BREVE },
    { 0x016D, 'u', LATIN_BREVE },
    { 0x016E, 'U', LATIN_RING },
    { 0x016F, 'u', LATIN_RING },
    { 0x0170, 'U', LATIN_DOUBLE_ACUTE },
    { 0x0171, 'u', LATIN_DOUBLE_ACUTE },
    { 0x0172, 'U', LATIN_OGONEK },
    { 0x0173, 'u', LATIN_OGONEK },
    { 0x0174, 'W', LATIN_CIRCUMFLEX },
    { 0x0175, 'w', LATIN_CIRCUMFLEX },
    { 0x0176, 'Y', LATIN_CIRCUMFLEX },
    { 0x0177, 'y', LATIN_CIRCUMFLEX },
    { 0x0178, 'Y', LATIN_DIAERESIS },
    { 0x0179, 'Z', LATIN_ACUTE },
    { 0x017A, 'z', LATIN_ACUTE },
    { 0x017B, 'Z', LATIN_DOT },
    { 0x017C, 'z', LATIN_DOT },
    { 0x017D, 'Z', LATIN_CARON },
    { 0x017E, 'z', LATIN_CARON },
    { 0x0218, 'S', LATIN_COMMA_BELOW },
    { 0x0219, 's', LATIN_COMMA_BELOW },
    { 0x021A, 'T', LATIN_COMMA_BELOW },
    { 0x021B, 't', LATIN_COMMA_BELOW },
};

#define ACCENTED_COUNT (sizeof(kAccented) / sizeof(kAccented[0]))

uint32_t Latin_Next(const char **text) {
    const uint8_t *s = (const uint8_t *)*text;
    uint32_t value = s[0];
    if (value == 0u) {
        return 0u;
    }
    size_t extra = (value >= 0xF0u && value < 0xF8u) ? 3u
                 : (value >= 0xE0u && value < 0xF0u) ? 2u
                 : (value >= 0xC2u && value < 0xE0u) ? 1u : 0u;
    uint32_t whole = value & (0x3Fu >> extra);
    for (size_t i = 1u; i <= extra; ++i) {
        if ((s[i] & 0xC0u) != 0x80u) {
            *text += 1;
            return value;
        }
        whole = (whole << 6) | (s[i] & 0x3Fu);
    }
    *text += extra + 1u;
    return extra ? whole : value;
}

bool Latin_IsUtf8(const char *text) {
    const char *at = text;
    for (;;) {
        const char *before = at;
        uint32_t character = Latin_Next(&at);
        if (character == 0u) {
            return true;
        }
        if (character >= 0x80u && at - before == 1) {
            return false;
        }
    }
}

size_t Latin_Encode(uint32_t character, char *out) {
    if (character < 0x80u) {
        out[0] = (char)character;
        return 1u;
    }
    if (character < 0x800u) {
        out[0] = (char)(0xC0u | (character >> 6));
        out[1] = (char)(0x80u | (character & 0x3Fu));
        return 2u;
    }
    if (character < 0x10000u) {
        out[0] = (char)(0xE0u | (character >> 12));
        out[1] = (char)(0x80u | ((character >> 6) & 0x3Fu));
        out[2] = (char)(0x80u | (character & 0x3Fu));
        return 3u;
    }
    return 0u;
}

uint32_t Latin_Split(uint32_t character, LatinAccent *accent) {
    size_t low = 0u, high = ACCENTED_COUNT;
    if (accent) {
        *accent = LATIN_NO_ACCENT;
    }
    if (character < kAccented[0].character) {
        return character;
    }
    while (low < high) {
        size_t middle = (low + high) / 2u;
        if (kAccented[middle].character < character) {
            low = middle + 1u;
        } else {
            high = middle;
        }
    }
    if (low == ACCENTED_COUNT || kAccented[low].character != character) {
        return character;
    }
    if (accent) {
        *accent = (LatinAccent)kAccented[low].accent;
    }
    return (uint8_t)kAccented[low].letter;
}

uint32_t Latin_Join(uint32_t letter, uint32_t mark) {
    LatinAccent accent;
    switch (mark) {
        case 0x0300: accent = LATIN_GRAVE; break;
        case 0x0301: accent = LATIN_ACUTE; break;
        case 0x0302: accent = LATIN_CIRCUMFLEX; break;
        case 0x0303: accent = LATIN_TILDE; break;
        case 0x0304: accent = LATIN_MACRON; break;
        case 0x0306: accent = LATIN_BREVE; break;
        case 0x0307: accent = LATIN_DOT; break;
        case 0x0308: accent = LATIN_DIAERESIS; break;
        case 0x030A: accent = LATIN_RING; break;
        case 0x030B: accent = LATIN_DOUBLE_ACUTE; break;
        case 0x030C: accent = LATIN_CARON; break;
        case 0x0326: accent = LATIN_COMMA_BELOW; break;
        case 0x0327: accent = LATIN_CEDILLA; break;
        case 0x0328: accent = LATIN_OGONEK; break;
        default: return 0u;
    }
    for (size_t i = 0u; i < ACCENTED_COUNT; ++i) {
        if ((uint8_t)kAccented[i].letter != letter) {
            continue;
        }
        LatinAccent has = (LatinAccent)kAccented[i].accent;
        if (has == accent || (accent == LATIN_CARON && has == LATIN_APOSTROPHE) ||
            (accent == LATIN_CEDILLA && has == LATIN_COMMA_BELOW)) {
            return kAccented[i].character;
        }
    }
    return 0u;
}

const char *Latin_Plain(uint32_t character) {
    switch (character) {
        case 0x00A0: case 0x2009: case 0x202F: case 0x3000: return " ";
        case 0x00AD: case 0x200B: case 0x200E: case 0x200F: case 0xFEFF: return "";
        case 0x2010: case 0x2011: case 0x2012: case 0x2013: case 0x2014: case 0x2015: case 0x2212: return "-";
        case 0x00B4: case 0x2018: case 0x2019: case 0x201B: case 0x2032: return "'";
        case 0x201A: return ",";
        case 0x201C: case 0x201D: case 0x201E: case 0x2033: return "\"";
        case 0x2026: return "...";
        case 0x2044: return "/";
        case 0xFB01: return "fi";
        case 0xFB02: return "fl";
        default: return NULL;
    }
}

/* What a letter is filed under. Two-letter forms count as their first. */
static uint32_t filed_under(uint32_t character) {
    character = Latin_Split(character, NULL);
    switch (character) {
        case 0x00C6: case 0x00E6: return 'a';
        case 0x00D0: case 0x00F0: case 0x0110: case 0x0111: return 'd';
        case 0x00D8: case 0x00F8: case 0x0152: case 0x0153: return 'o';
        case 0x00DE: case 0x00FE: return 't';
        case 0x00DF: return 's';
        case 0x0126: case 0x0127: return 'h';
        case 0x0131: return 'i';
        case 0x0141: case 0x0142: return 'l';
        default: break;
    }
    return (character >= 'A' && character <= 'Z') ? character + 32u : character;
}

int Latin_Compare(const char *a, const char *b) {
    for (;;) {
        uint32_t x = filed_under(Latin_Next(&a));
        uint32_t y = filed_under(Latin_Next(&b));
        if (x != y) {
            return (x < y) ? -1 : 1;
        }
        if (x == 0u) {
            return 0;
        }
    }
}

char Latin_FiledUnder(const char *name) {
    uint32_t letter = filed_under(Latin_Next(&name));
    return (letter >= 'a' && letter <= 'z') ? (char)(letter - 32u) : 0;
}
