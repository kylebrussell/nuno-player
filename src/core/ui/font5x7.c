#include "font5x7.h"

#include <ctype.h>
#include <stddef.h>

static const GlyphPattern glyphs[] = {
    { ' ', { "     ", "     ", "     ", "     ", "     ", "     ", "     " } },
    { '!', { "  X  ", "  X  ", "  X  ", "  X  ", "  X  ", "     ", "  X  " } },
    { '"', { " X X ", " X X ", " X X ", "     ", "     ", "     ", "     " } },
    { '#', { " X X ", " X X ", "XXXXX", " X X ", "XXXXX", " X X ", " X X " } },
    { '$', { "  X  ", " XXXX", "X X  ", " XXX ", "  X X", "XXXX ", "  X  " } },
    { '&', { " XX  ", "X  X ", "X X  ", " X   ", "X X X", "X  X ", " XX X" } },
    { '(', { "   X ", "  X  ", " X   ", " X   ", " X   ", "  X  ", "   X " } },
    { ')', { " X   ", "  X  ", "   X ", "   X ", "   X ", "  X  ", " X   " } },
    { '*', { "     ", "  X  ", "X X X", " XXX ", "X X X", "  X  ", "     " } },
    { '+', { "     ", "  X  ", "  X  ", "XXXXX", "  X  ", "  X  ", "     " } },
    { ';', { "     ", "  X  ", "     ", "     ", "  X  ", "  X  ", " X   " } },
    { '=', { "     ", "     ", "XXXXX", "     ", "XXXXX", "     ", "     " } },
    { '@', { " XXX ", "X   X", "X XXX", "X X X", "X XXX", "X    ", " XXX " } },
    { '[', { " XXX ", " X   ", " X   ", " X   ", " X   ", " X   ", " XXX " } },
    { '\\', { "X    ", "X    ", " X   ", "  X  ", "   X ", "    X", "    X" } },
    { ']', { " XXX ", "   X ", "   X ", "   X ", "   X ", "   X ", " XXX " } },
    { '^', { "  X  ", " X X ", "X   X", "     ", "     ", "     ", "     " } },
    { '_', { "     ", "     ", "     ", "     ", "     ", "     ", "XXXXX" } },
    { '`', { " X   ", "  X  ", "     ", "     ", "     ", "     ", "     " } },
    { '{', { "   XX", "  X  ", "  X  ", " X   ", "  X  ", "  X  ", "   XX" } },
    { '|', { "  X  ", "  X  ", "  X  ", "  X  ", "  X  ", "  X  ", "  X  " } },
    { '}', { "XX   ", "  X  ", "  X  ", "   X ", "  X  ", "  X  ", "XX   " } },
    { '~', { "     ", "     ", " X   ", "X X X", "   X ", "     ", "     " } },
    { '\'', { "  X  ", "  X  ", " X   ", "     ", "     ", "     ", "     " } },
    { ',', { "     ", "     ", "     ", "     ", "     ", "  X  ", " X   " } },
    { '-', { "     ", "     ", "     ", " XXX ", "     ", "     ", "     " } },
    { '.', { "     ", "     ", "     ", "     ", "     ", "  X  ", "     " } },
    { ':', { "     ", "  X  ", "     ", "     ", "     ", "  X  ", "     " } },
    { '/', { "    X", "    X", "   X ", "  X  ", " X   ", "X    ", "X    " } },
    { '%', { "XX  X", "XX  X", "   X ", "  X  ", " X   ", "X  XX", "X  XX" } },
    { '<', { "   X ", "  X  ", " X   ", "X    ", " X   ", "  X  ", "   X " } },
    { '>', { " X   ", "  X  ", "   X ", "    X", "   X ", "  X  ", " X   " } },
    { '?', { " XXX ", "X   X", "    X", "   X ", "  X  ", "     ", "  X  " } },
    { '0', { " XXX ", "X   X", "X  XX", "X X X", "XX  X", "X   X", " XXX " } },
    { '1', { "  X  ", " XX  ", "  X  ", "  X  ", "  X  ", "  X  ", "XXXXX" } },
    { '2', { " XXX ", "X   X", "    X", "   X ", "  X  ", " X   ", "XXXXX" } },
    { '3', { " XXX ", "X   X", "    X", "  XX ", "    X", "X   X", " XXX " } },
    { '4', { "   X ", "  XX ", " X X ", "X  X ", "XXXXX", "   X ", "   X " } },
    { '5', { "XXXXX", "X    ", "X    ", "XXXX ", "    X", "    X", "XXXX " } },
    { '6', { " XXX ", "X   X", "X    ", "XXXX ", "X   X", "X   X", " XXX " } },
    { '7', { "XXXXX", "    X", "   X ", "  X  ", "  X  ", "  X  ", "  X  " } },
    { '8', { " XXX ", "X   X", "X   X", " XXX ", "X   X", "X   X", " XXX " } },
    { '9', { " XXX ", "X   X", "X   X", " XXXX", "    X", "X   X", " XXX " } },
    { 'A', { " XXX ", "X   X", "X   X", "XXXXX", "X   X", "X   X", "X   X" } },
    { 'B', { "XXXX ", "X   X", "X   X", "XXXX ", "X   X", "X   X", "XXXX " } },
    { 'C', { " XXX ", "X   X", "X    ", "X    ", "X    ", "X   X", " XXX " } },
    { 'D', { "XXXX ", "X   X", "X   X", "X   X", "X   X", "X   X", "XXXX " } },
    { 'E', { "XXXXX", "X    ", "X    ", "XXXX ", "X    ", "X    ", "XXXXX" } },
    { 'F', { "XXXXX", "X    ", "X    ", "XXXX ", "X    ", "X    ", "X    " } },
    { 'G', { " XXX ", "X   X", "X    ", "X XXX", "X   X", "X   X", " XXXX" } },
    { 'H', { "X   X", "X   X", "X   X", "XXXXX", "X   X", "X   X", "X   X" } },
    { 'I', { "XXXXX", "  X  ", "  X  ", "  X  ", "  X  ", "  X  ", "XXXXX" } },
    { 'J', { "  XXX", "   X ", "   X ", "   X ", "   X ", "X  X ", " XX  " } },
    { 'K', { "X   X", "X  X ", "X X  ", "XX   ", "X X  ", "X  X ", "X   X" } },
    { 'L', { "X    ", "X    ", "X    ", "X    ", "X    ", "X    ", "XXXXX" } },
    { 'M', { "X   X", "XX XX", "X X X", "X   X", "X   X", "X   X", "X   X" } },
    { 'N', { "X   X", "XX  X", "X X X", "X  XX", "X   X", "X   X", "X   X" } },
    { 'O', { " XXX ", "X   X", "X   X", "X   X", "X   X", "X   X", " XXX " } },
    { 'P', { "XXXX ", "X   X", "X   X", "XXXX ", "X    ", "X    ", "X    " } },
    { 'Q', { " XXX ", "X   X", "X   X", "X   X", "X X X", "X  X ", " XX X" } },
    { 'R', { "XXXX ", "X   X", "X   X", "XXXX ", "X X  ", "X  X ", "X   X" } },
    { 'S', { " XXXX", "X    ", "X    ", " XXX ", "    X", "    X", "XXXX " } },
    { 'T', { "XXXXX", "  X  ", "  X  ", "  X  ", "  X  ", "  X  ", "  X  " } },
    { 'U', { "X   X", "X   X", "X   X", "X   X", "X   X", "X   X", " XXX " } },
    { 'V', { "X   X", "X   X", "X   X", "X   X", " X X ", " X X ", "  X  " } },
    { 'W', { "X   X", "X   X", "X   X", "X X X", "X X X", "XX XX", "X   X" } },
    { 'X', { "X   X", "X   X", " X X ", "  X  ", " X X ", "X   X", "X   X" } },
    { 'Y', { "X   X", "X   X", " X X ", "  X  ", "  X  ", "  X  ", "  X  " } },
    { 'Z', { "XXXXX", "    X", "   X ", "  X  ", " X   ", "X    ", "XXXXX" } }
};

const GlyphPattern *Font_FindGlyph(char c) {
    char upper = (char)toupper((unsigned char)c);
    for (size_t i = 0; i < sizeof(glyphs) / sizeof(glyphs[0]); ++i) {
        if (glyphs[i].ch == upper) {
            return &glyphs[i];
        }
    }
    return NULL;
}

int Font_GlyphAdvance(char c, int scale) {
    return ((c == ' ' || Font_FindGlyph(c) == NULL) ? 4 : 6) * scale;
}

int Font_MeasureText(const char *text, int scale) {
    int width = 0;
    for (size_t i = 0; text && text[i] != '\0'; ++i) {
        width += Font_GlyphAdvance(text[i], scale);
    }
    return width;
}
