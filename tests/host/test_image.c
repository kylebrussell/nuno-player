#include "nuno/image.h"
#include "unity.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void setUp(void) {}
void tearDown(void) {}

/*
 * Eight files with the same 48 x 32 picture. The square in the middle has a red
 * and a green quarter above a blue one and a ramp from black to white in eight
 * steps; the eight columns on either side, which have to be cropped, are
 * magenta. In the PNGs with transparency the ramp is black fading out.
 */

/* 4:2:0, a restart marker after every second MCU, fill bytes before markers. */
static const uint8_t baseline_jpg[428] = {
    255, 216, 255, 224, 0, 16, 74, 70, 73, 70, 0, 1, 1, 0, 0, 1, 0, 1, 0, 0,
    255, 219, 0, 67, 0, 6, 4, 5, 6, 5, 4, 6, 6, 5, 6, 7, 7, 6, 8, 10,
    16, 10, 10, 9, 9, 10, 20, 14, 15, 12, 16, 23, 20, 24, 24, 23, 20, 22, 22, 26,
    29, 37, 31, 26, 27, 35, 28, 22, 22, 32, 44, 32, 35, 38, 39, 41, 42, 41, 25, 31,
    45, 48, 45, 40, 48, 37, 40, 41, 40, 255, 219, 0, 67, 1, 7, 7, 7, 10, 8, 10,
    19, 10, 10, 19, 40, 26, 22, 26, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40,
    40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40,
    40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 255, 221,
    0, 4, 0, 2, 255, 192, 0, 17, 8, 0, 32, 0, 48, 3, 1, 34, 0, 2, 17, 1,
    3, 17, 1, 255, 255, 255, 255, 255, 255, 196, 0, 25, 0, 0, 3, 1, 1, 1, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 4, 5, 6, 7, 0, 8, 255, 255, 255, 255, 255,
    255, 196, 0, 24, 1, 1, 1, 0, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 7, 5, 0, 4, 6, 255, 255, 255, 255, 255, 255, 196, 0, 24, 16, 1, 0, 3, 1,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 7, 66, 129, 194, 255, 255, 255,
    255, 255, 255, 196, 0, 32, 17, 0, 1, 3, 4, 2, 3, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 68, 130, 194, 3, 6, 7, 67, 1, 65, 4, 66, 131, 255, 218, 0, 12,
    3, 1, 0, 2, 17, 3, 17, 0, 63, 0, 66, 76, 114, 76, 189, 126, 39, 116, 71, 58,
    221, 28, 171, 74, 42, 198, 181, 250, 7, 178, 146, 71, 192, 255, 255, 255, 208, 12, 180, 200,
    181, 95, 30, 41, 100, 139, 56, 157, 95, 206, 103, 33, 87, 72, 82, 79, 37, 124, 134, 153,
    241, 63, 255, 255, 255, 209, 201, 194, 198, 20, 222, 197, 5, 140, 41, 189, 187, 11, 175, 75,
    162, 105, 120, 126, 199, 176, 162, 250, 111, 108, 5, 191, 69, 244, 222, 216, 11, 45, 61, 205,
    144, 149, 100, 111, 108, 143, 255, 217,
};

/* The same coefficients in ten scans, with spectral selection and refinement. */
static const uint8_t progressive_jpg[649] = {
    255, 216, 255, 224, 0, 16, 74, 70, 73, 70, 0, 1, 1, 0, 0, 1, 0, 1, 0, 0,
    255, 219, 0, 67, 0, 6, 4, 5, 6, 5, 4, 6, 6, 5, 6, 7, 7, 6, 8, 10,
    16, 10, 10, 9, 9, 10, 20, 14, 15, 12, 16, 23, 20, 24, 24, 23, 20, 22, 22, 26,
    29, 37, 31, 26, 27, 35, 28, 22, 22, 32, 44, 32, 35, 38, 39, 41, 42, 41, 25, 31,
    45, 48, 45, 40, 48, 37, 40, 41, 40, 255, 219, 0, 67, 1, 7, 7, 7, 10, 8, 10,
    19, 10, 10, 19, 40, 26, 22, 26, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40,
    40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40,
    40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 255, 194,
    0, 17, 8, 0, 32, 0, 48, 3, 1, 34, 0, 2, 17, 1, 3, 17, 1, 255, 196, 0,
    25, 0, 0, 2, 3, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 4, 5,
    0, 3, 6, 7, 255, 196, 0, 24, 1, 1, 0, 3, 1, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 6, 0, 4, 5, 2, 255, 218, 0, 12, 3, 1, 0, 2, 17, 3,
    17, 0, 0, 1, 0, 35, 66, 190, 230, 54, 82, 216, 208, 248, 49, 35, 33, 238, 34, 122,
    137, 45, 201, 85, 181, 99, 224, 118, 28, 6, 255, 0, 1, 18, 255, 0, 255, 196, 0, 24,
    16, 1, 1, 0, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 5, 0, 16,
    32, 48, 255, 218, 0, 8, 1, 1, 0, 1, 5, 2, 238, 100, 94, 166, 69, 227, 255, 196,
    0, 30, 17, 0, 1, 4, 1, 5, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    6, 67, 129, 193, 2, 3, 5, 65, 66, 130, 255, 218, 0, 8, 1, 3, 17, 1, 63, 1,
    204, 84, 181, 52, 36, 221, 243, 98, 133, 185, 163, 71, 147, 100, 239, 22, 127, 255, 196, 0,
    28, 17, 0, 1, 4, 3, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 5,
    66, 129, 193, 2, 6, 67, 16, 255, 218, 0, 8, 1, 2, 17, 1, 63, 1, 94, 231, 52,
    102, 107, 221, 34, 252, 85, 100, 208, 146, 248, 179, 255, 196, 0, 20, 16, 1, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 64, 255, 218, 0, 8, 1, 1, 0,
    6, 63, 2, 71, 255, 196, 0, 26, 16, 0, 3, 1, 0, 3, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 65, 81, 240, 0, 16, 32, 48, 255, 218, 0, 8, 1, 1, 0, 1,
    63, 33, 247, 25, 224, 159, 81, 158, 9, 241, 255, 218, 0, 12, 3, 1, 0, 2, 17, 3,
    17, 0, 0, 16, 86, 128, 192, 4, 31, 255, 196, 0, 21, 17, 1, 1, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 32, 65, 255, 218, 0, 8, 1, 3, 17, 1,
    63, 16, 132, 235, 198, 127, 255, 196, 0, 23, 17, 0, 3, 1, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 1, 16, 65, 255, 218, 0, 8, 1, 2, 17, 1, 63,
    16, 3, 51, 157, 128, 255, 196, 0, 24, 16, 1, 1, 0, 3, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 193, 0, 16, 32, 48, 255, 218, 0, 8, 1, 1, 0, 1, 63,
    16, 238, 245, 117, 189, 92, 127, 255, 217,
};

/* The same again, with one scan per component. */
static const uint8_t separate_jpg[460] = {
    255, 216, 255, 224, 0, 16, 74, 70, 73, 70, 0, 1, 1, 0, 0, 1, 0, 1, 0, 0,
    255, 219, 0, 67, 0, 6, 4, 5, 6, 5, 4, 6, 6, 5, 6, 7, 7, 6, 8, 10,
    16, 10, 10, 9, 9, 10, 20, 14, 15, 12, 16, 23, 20, 24, 24, 23, 20, 22, 22, 26,
    29, 37, 31, 26, 27, 35, 28, 22, 22, 32, 44, 32, 35, 38, 39, 41, 42, 41, 25, 31,
    45, 48, 45, 40, 48, 37, 40, 41, 40, 255, 219, 0, 67, 1, 7, 7, 7, 10, 8, 10,
    19, 10, 10, 19, 40, 26, 22, 26, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40,
    40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40,
    40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 255, 192,
    0, 17, 8, 0, 32, 0, 48, 3, 1, 34, 0, 2, 17, 1, 3, 17, 1, 255, 196, 0,
    25, 0, 1, 0, 2, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 5,
    6, 4, 7, 8, 255, 196, 0, 24, 16, 1, 0, 3, 1, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 7, 66, 129, 194, 255, 218, 0, 8, 1, 1, 0, 0, 63, 0,
    129, 67, 11, 88, 141, 16, 194, 214, 35, 69, 20, 98, 198, 20, 222, 221, 133, 23, 211, 123,
    104, 17, 69, 24, 177, 133, 55, 183, 97, 69, 244, 222, 218, 5, 255, 196, 0, 23, 1, 1,
    0, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 7, 0, 5, 6, 255,
    196, 0, 29, 17, 0, 1, 3, 5, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 6, 130, 194, 1, 3, 7, 67, 68, 65, 255, 218, 0, 8, 1, 2, 17, 0, 63, 0,
    190, 94, 115, 186, 33, 173, 255, 0, 4, 60, 121, 210, 201, 9, 53, 49, 234, 189, 46, 137,
    18, 123, 155, 35, 255, 196, 0, 23, 1, 1, 0, 3, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 7, 3, 5, 6, 255, 196, 0, 31, 17, 0, 1, 4, 0, 7, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 7, 68, 130, 194, 3, 4, 6, 65, 66,
    67, 131, 255, 218, 0, 8, 1, 3, 17, 0, 63, 0, 115, 198, 216, 30, 84, 154, 78, 132,
    233, 59, 191, 59, 150, 234, 27, 105, 212, 193, 100, 249, 9, 90, 35, 190, 54, 63, 255, 217,
};

/* Not converted to YCbCr, which an Adobe marker says. */
static const uint8_t rgb_jpg[338] = {
    255, 216, 255, 238, 0, 14, 65, 100, 111, 98, 101, 0, 100, 0, 0, 0, 0, 0, 255, 219,
    0, 67, 0, 6, 4, 5, 6, 5, 4, 6, 6, 5, 6, 7, 7, 6, 8, 10, 16, 10,
    10, 9, 9, 10, 20, 14, 15, 12, 16, 23, 20, 24, 24, 23, 20, 22, 22, 26, 29, 37,
    31, 26, 27, 35, 28, 22, 22, 32, 44, 32, 35, 38, 39, 41, 42, 41, 25, 31, 45, 48,
    45, 40, 48, 37, 40, 41, 40, 255, 192, 0, 17, 8, 0, 32, 0, 48, 3, 1, 17, 0,
    2, 17, 0, 3, 17, 0, 255, 196, 0, 24, 0, 1, 0, 3, 1, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 6, 8, 9, 7, 255, 196, 0, 26, 1, 0, 2, 3,
    1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 8, 6, 7, 9, 3, 4,
    255, 196, 0, 24, 16, 1, 0, 3, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 7, 66, 129, 194, 255, 196, 0, 24, 17, 1, 0, 3, 1, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 7, 66, 129, 194, 255, 218, 0, 12, 3, 1, 0, 2,
    17, 3, 17, 0, 63, 0, 181, 37, 80, 212, 162, 41, 67, 52, 192, 20, 4, 228, 61, 192,
    13, 44, 33, 237, 30, 0, 68, 82, 134, 105, 128, 40, 9, 200, 123, 128, 26, 88, 67, 218,
    60, 0, 205, 53, 134, 129, 128, 36, 49, 133, 55, 183, 104, 194, 155, 217, 48, 140, 41, 189,
    174, 20, 95, 77, 236, 225, 69, 244, 222, 206, 20, 95, 77, 237, 210, 89, 232, 178, 64, 25,
    166, 176, 208, 48, 4, 134, 48, 166, 246, 237, 24, 83, 123, 38, 17, 133, 55, 181, 194, 139,
    233, 189, 156, 40, 190, 155, 217, 194, 139, 233, 189, 186, 75, 61, 22, 75, 255, 217,
};

/* CMYK, converted to YCCK. */
static const uint8_t ycck_jpg[377] = {
    255, 216, 255, 238, 0, 14, 65, 100, 111, 98, 101, 0, 100, 0, 0, 0, 0, 2, 255, 219,
    0, 67, 0, 6, 4, 5, 6, 5, 4, 6, 6, 5, 6, 7, 7, 6, 8, 10, 16, 10,
    10, 9, 9, 10, 20, 14, 15, 12, 16, 23, 20, 24, 24, 23, 20, 22, 22, 26, 29, 37,
    31, 26, 27, 35, 28, 22, 22, 32, 44, 32, 35, 38, 39, 41, 42, 41, 25, 31, 45, 48,
    45, 40, 48, 37, 40, 41, 40, 255, 192, 0, 20, 8, 0, 32, 0, 48, 4, 1, 34, 0,
    2, 17, 0, 3, 17, 0, 4, 17, 0, 255, 196, 0, 25, 0, 0, 3, 1, 1, 1, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 7, 8, 3, 6, 5, 255, 196, 0, 25,
    1, 0, 3, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 6, 7, 8,
    5, 2, 4, 255, 196, 0, 20, 16, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 255, 196, 0, 43, 17, 0, 1, 0, 6, 8, 6, 3, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 6, 7, 69, 131, 193, 195, 4, 5, 8, 67, 129, 130, 132,
    194, 1, 2, 54, 65, 68, 70, 3, 177, 240, 255, 218, 0, 14, 4, 1, 0, 2, 17, 3,
    17, 4, 17, 0, 63, 0, 247, 91, 49, 108, 31, 82, 45, 167, 51, 9, 187, 159, 177, 73,
    36, 23, 25, 160, 5, 33, 182, 82, 28, 117, 61, 246, 17, 40, 75, 37, 123, 86, 146, 112,
    26, 146, 120, 249, 160, 6, 169, 84, 106, 149, 214, 134, 96, 106, 37, 157, 90, 203, 213, 117,
    82, 77, 117, 118, 208, 119, 184, 29, 67, 151, 117, 4, 141, 62, 239, 24, 2, 170, 21, 186,
    226, 97, 168, 148, 248, 185, 160, 8, 61, 120, 32, 241, 202, 163, 106, 186, 222, 50, 43, 155,
    156, 96, 79, 43, 243, 170, 16, 157, 95, 223, 192, 11, 33, 27, 172, 135, 173, 102, 179, 94,
    108, 20, 171, 133, 144, 251, 97, 64, 43, 206, 150, 162, 254, 237, 192, 255, 217,
};

/* All five row filters. */
static const uint8_t rgb_png[253] = {
    137, 80, 78, 71, 13, 10, 26, 10, 0, 0, 0, 13, 73, 72, 68, 82, 0, 0, 0, 48,
    0, 0, 0, 32, 8, 2, 0, 0, 0, 219, 182, 108, 75, 0, 0, 0, 196, 73, 68, 65,
    84, 120, 218, 99, 248, 207, 240, 31, 43, 186, 35, 39, 71, 18, 146, 219, 162, 65, 18, 194,
    101, 47, 35, 16, 51, 96, 3, 119, 229, 228, 25, 72, 1, 78, 211, 184, 72, 82, 255, 208,
    231, 58, 86, 113, 38, 134, 65, 6, 152, 27, 24, 26, 176, 74, 188, 231, 159, 64, 146, 65,
    11, 189, 89, 73, 82, 95, 184, 44, 7, 171, 56, 203, 96, 11, 33, 134, 209, 68, 61, 154,
    168, 71, 19, 245, 104, 162, 30, 77, 212, 163, 137, 154, 74, 137, 90, 222, 232, 50, 73, 30,
    123, 116, 78, 15, 72, 170, 168, 168, 192, 73, 85, 85, 85, 60, 108, 6, 70, 134, 33, 158,
    168, 39, 72, 190, 34, 201, 160, 143, 207, 167, 3, 73, 33, 33, 33, 56, 41, 44, 44, 140,
    135, 205, 208, 200, 48, 196, 19, 181, 156, 209, 37, 146, 16, 196, 52, 21, 48, 240, 0, 131,
    92, 48, 152, 8, 6, 219, 192, 224, 22, 24, 252, 135, 128, 209, 68, 61, 154, 168, 71, 19,
    245, 104, 162, 30, 77, 212, 163, 137, 154, 58, 137, 26, 0, 97, 198, 55, 232, 66, 214, 199,
    34, 0, 0, 0, 0, 73, 69, 78, 68, 174, 66, 96, 130,
};

/* 16 bits, dynamic Huffman codes, several IDAT chunks. */
static const uint8_t rgba16_png[390] = {
    137, 80, 78, 71, 13, 10, 26, 10, 0, 0, 0, 13, 73, 72, 68, 82, 0, 0, 0, 48,
    0, 0, 0, 32, 16, 6, 0, 0, 0, 4, 68, 39, 95, 0, 0, 0, 40, 73, 68, 65,
    84, 120, 218, 237, 215, 33, 14, 131, 48, 20, 198, 241, 110, 3, 131, 193, 96, 48, 227, 6,
    19, 28, 1, 59, 142, 130, 225, 6, 28, 1, 5, 26, 195, 9, 118, 142, 25, 4, 2, 38,
    54, 30, 126, 30, 94, 0, 0, 0, 40, 73, 68, 65, 84, 67, 130, 128, 112, 2, 22, 44,
    98, 89, 202, 178, 23, 146, 255, 39, 154, 180, 164, 105, 242, 104, 222, 47, 53, 230, 89, 169,
    121, 94, 70, 189, 60, 30, 231, 179, 231, 41, 177, 4, 65, 237, 104, 161, 149, 0, 0, 0,
    40, 73, 68, 65, 84, 150, 89, 150, 220, 249, 207, 103, 24, 214, 181, 254, 254, 83, 146, 40,
    149, 36, 203, 168, 151, 113, 180, 237, 52, 149, 43, 64, 81, 92, 175, 166, 41, 119, 126, 28,
    151, 101, 20, 233, 239, 59, 69, 55, 191, 0, 0, 0, 40, 73, 68, 65, 84, 63, 42, 34,
    154, 3, 45, 72, 182, 5, 25, 220, 65, 217, 96, 0, 6, 96, 0, 6, 96, 0, 6, 96,
    0, 6, 96, 0, 6, 96, 0, 6, 96, 0, 6, 96, 0, 6, 236, 201, 128, 233, 88, 63,
    79, 0, 0, 0, 40, 73, 68, 65, 84, 32, 112, 156, 219, 77, 174, 0, 175, 87, 24, 94,
    46, 235, 213, 182, 253, 60, 111, 154, 223, 126, 215, 191, 192, 155, 13, 72, 83, 215, 237, 123,
    185, 31, 48, 77, 93, 151, 231, 235, 213, 19, 175, 237, 43, 0, 0, 0, 40, 73, 68, 65,
    84, 97, 248, 215, 124, 107, 253, 48, 96, 239, 6, 120, 158, 239, 87, 149, 100, 11, 186, 223,
    37, 91, 208, 214, 250, 241, 14, 216, 251, 59, 0, 3, 48, 0, 3, 48, 0, 3, 48, 0,
    3, 135, 232, 184, 170, 0, 0, 0, 21, 73, 68, 65, 84, 48, 0, 3, 48, 0, 3, 48,
    0, 3, 48, 0, 3, 48, 224, 251, 188, 1, 24, 115, 105, 38, 160, 229, 215, 92, 0, 0,
    0, 0, 73, 69, 78, 68, 174, 66, 96, 130,
};

/* 16 colours, some of them transparent. */
static const uint8_t palette_png[163] = {
    137, 80, 78, 71, 13, 10, 26, 10, 0, 0, 0, 13, 73, 72, 68, 82, 0, 0, 0, 48,
    0, 0, 0, 32, 4, 3, 0, 0, 0, 166, 250, 230, 47, 0, 0, 0, 36, 80, 76, 84,
    69, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 255, 0, 255, 220, 30, 30, 30, 180, 40, 30, 50, 210, 0, 0, 0, 191, 56, 142,
    202, 0, 0, 0, 7, 116, 82, 78, 83, 0, 37, 73, 110, 146, 183, 219, 200, 13, 155, 104,
    0, 0, 0, 39, 73, 68, 65, 84, 120, 1, 99, 40, 7, 130, 14, 40, 152, 9, 5, 32,
    49, 134, 81, 137, 1, 147, 88, 5, 5, 187, 211, 66, 93, 140, 149, 4, 25, 70, 37, 6,
    76, 2, 0, 160, 214, 126, 144, 141, 9, 207, 56, 0, 0, 0, 0, 73, 69, 78, 68, 174,
    66, 96, 130,
};

static const struct {
    const char *name;
    const uint8_t *data;
    size_t size;
} s_files[] = {
    { "baseline_jpg", baseline_jpg, sizeof(baseline_jpg) },
    { "progressive_jpg", progressive_jpg, sizeof(progressive_jpg) },
    { "separate_jpg", separate_jpg, sizeof(separate_jpg) },
    { "rgb_jpg", rgb_jpg, sizeof(rgb_jpg) },
    { "ycck_jpg", ycck_jpg, sizeof(ycck_jpg) },
    { "rgb_png", rgb_png, sizeof(rgb_png) },
    { "rgba16_png", rgba16_png, sizeof(rgba16_png) },
    { "palette_png", palette_png, sizeof(palette_png) },
};
#define FILE_COUNT (sizeof(s_files) / sizeof(s_files[0]))

/* --- Decoding from memory --------------------------------------------- */

#define MAX_SIZE 240
#define GUARD 64

typedef struct {
    const uint8_t *data;
    size_t size;
    size_t at;
    int polls_left; /* negative: never stop */
} Memory;

static uint64_t s_work[(IMAGE_WORK_BYTES + GUARD) / 8];
static uint16_t s_out[MAX_SIZE * MAX_SIZE + GUARD];

static size_t read_memory(void *context, void *out, size_t bytes) {
    Memory *memory = context;
    size_t left = memory->size - memory->at;
    bytes = bytes < left ? bytes : left;
    memcpy(out, memory->data + memory->at, bytes);
    memory->at += bytes;
    return bytes;
}

static bool keep_going(void *context) {
    Memory *memory = context;
    return memory->polls_left < 0 || memory->polls_left-- > 0;
}

static ImageResult decode_with(Memory memory, int size, size_t work_bytes) {
    uint8_t *work_end = (uint8_t *)s_work + work_bytes;
    uint16_t *out_end = s_out + size * size;
    memset(s_out, 0, sizeof(s_out));
    memset(work_end, 0xA5, GUARD);
    memset(out_end, 0xA5, GUARD * sizeof(s_out[0]));

    ImageSource source = { read_memory, keep_going, &memory, s_work, work_bytes };
    ImageResult result = Image_DecodeSquare(&source, s_out, size);

    for (int i = 0; i < GUARD; ++i) {
        TEST_ASSERT_EQUAL_HEX8(0xA5, work_end[i]);
        TEST_ASSERT_EQUAL_HEX16(0xA5A5, out_end[i]);
    }
    return result;
}

static ImageResult decode(const uint8_t *data, size_t bytes, int size) {
    return decode_with((Memory){ data, bytes, 0, -1 }, size, IMAGE_WORK_BYTES);
}

/* --- Looking at the result -------------------------------------------- */

typedef struct {
    int r, g, b;
} Colour;

/* The average of an area given in 32nds of the picture. */
static Colour area(int size, int x0, int y0, int x1, int y1) {
    long r = 0, g = 0, b = 0, count = 0;
    for (int y = y0 * size / 32; y < (y1 * size + 31) / 32; ++y) {
        for (int x = x0 * size / 32; x < (x1 * size + 31) / 32; ++x, ++count) {
            uint16_t pixel = s_out[y * size + x];
            r += pixel >> 11;
            g += (pixel >> 5) & 63;
            b += pixel & 31;
        }
    }
    return (Colour){ (int)(r * 255 / (31 * count)), (int)(g * 255 / (63 * count)),
                     (int)(b * 255 / (31 * count)) };
}

#define ASSERT_COLOUR(red, green, blue, tolerance, colour, name) do { \
    Colour found_ = (colour); \
    TEST_ASSERT_INT_WITHIN_MESSAGE(tolerance, red, found_.r, name); \
    TEST_ASSERT_INT_WITHIN_MESSAGE(tolerance, green, found_.g, name); \
    TEST_ASSERT_INT_WITHIN_MESSAGE(tolerance, blue, found_.b, name); \
} while (0)

static void check_picture(int size, const char *name) {
    ASSERT_COLOUR(220, 30, 30, 10, area(size, 4, 4, 12, 12), name);
    ASSERT_COLOUR(30, 180, 40, 10, area(size, 20, 4, 28, 12), name);
    ASSERT_COLOUR(30, 50, 210, 10, area(size, 4, 20, 12, 28), name);
    ASSERT_COLOUR(127, 127, 127, 14, area(size, 17, 20, 31, 28), name);
    if (size >= 32) {
        /* Nothing of the cropped part, and the ends of the ramp. */
        ASSERT_COLOUR(220, 30, 30, 40, area(size, 1, 4, 2, 12), name);
        ASSERT_COLOUR(30, 180, 40, 40, area(size, 30, 4, 31, 12), name);
        ASSERT_COLOUR(18, 18, 18, 24, area(size, 17, 20, 18, 28), name);
        ASSERT_COLOUR(245, 245, 245, 20, area(size, 30, 20, 31, 28), name);
    }
}

static void test_the_same_picture_in_every_format(void) {
    static const int sizes[] = { 9, 12, 16, 32, 33, 100, 140, 240 };
    for (size_t i = 0; i < FILE_COUNT; ++i) {
        for (size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); ++s) {
            char name[64];
            snprintf(name, sizeof(name), "%s at %d", s_files[i].name, sizes[s]);
            TEST_ASSERT_EQUAL_MESSAGE(IMAGE_OK, decode(s_files[i].data, s_files[i].size, sizes[s]), name);
            check_picture(sizes[s], name);
        }
    }
}

static void test_the_order_of_the_scans_makes_no_difference(void) {
    static uint16_t expected[MAX_SIZE * MAX_SIZE];
    for (int size = 3; size <= MAX_SIZE; size = size * 3 / 2) {
        size_t bytes = (size_t)(size * size) * sizeof(expected[0]);
        TEST_ASSERT_EQUAL(IMAGE_OK, decode(baseline_jpg, sizeof(baseline_jpg), size));
        memcpy(expected, s_out, bytes);
        TEST_ASSERT_EQUAL(IMAGE_OK, decode(progressive_jpg, sizeof(progressive_jpg), size));
        TEST_ASSERT_EQUAL_MEMORY(expected, s_out, bytes);
        TEST_ASSERT_EQUAL(IMAGE_OK, decode(separate_jpg, sizeof(separate_jpg), size));
        TEST_ASSERT_EQUAL_MEMORY(expected, s_out, bytes);
    }
}

/* --- Making big files ------------------------------------------------- */

static uint8_t s_big[2600000];
static size_t s_big_size;

static void add_byte(int byte) {
    TEST_ASSERT_TRUE(s_big_size < sizeof(s_big));
    s_big[s_big_size++] = (uint8_t)byte;
}

static void add_number(uint32_t value, int bytes) {
    while (bytes-- > 0) {
        add_byte((int)(value >> (8 * bytes)) & 255);
    }
}

static void add_bytes(const void *data, size_t size) {
    for (size_t i = 0; i < size; ++i) {
        add_byte(((const uint8_t *)data)[i]);
    }
}

/* An 8-bit grey PNG that is not compressed. Every row goes evenly from `left`
 * to `right`. */
static void make_png(uint32_t width, uint32_t height, int left, int right) {
    s_big_size = 0;
    add_bytes("\x89PNG\r\n\x1a\n\0\0\0\rIHDR", 16);
    add_number(width, 4);
    add_number(height, 4);
    add_bytes("\x08\0\0\0\0crc.", 9);
    add_number(2 + height * (5 + 1 + width), 4);
    add_bytes("IDAT\x78\x01", 6);
    for (uint32_t y = 0; y < height; ++y) {
        uint32_t length = width + 1;
        add_byte(y + 1 == height);
        add_byte((int)(length & 255));
        add_byte((int)(length >> 8));
        add_byte((int)(~length & 255));
        add_byte((int)(~length >> 8 & 255));
        add_byte(0);
        for (uint32_t x = 0; x < width; ++x) {
            add_byte(left + (int)(x * (uint32_t)(right - left + 1) / width));
        }
    }
}

static uint32_t s_bits;
static int s_bit_count;

static void add_bits(uint32_t value, int count) {
    while (count-- > 0) {
        s_bits = s_bits << 1 | (value >> count & 1u);
        if (++s_bit_count == 8) {
            add_byte((int)(s_bits & 255u));
            if ((s_bits & 255u) == 255u) {
                add_byte(0);
            }
            s_bit_count = 0;
        }
    }
}

/* A 4:2:0 JPEG of flat blocks that go from black on the left to white. */
static void make_jpeg(uint32_t width, uint32_t height, bool progressive) {
    static const uint8_t frame[] = { 8, 0, 0, 0, 0, 3, 1, 0x22, 0, 2, 0x11, 0, 3, 0x11, 0 };
    static const uint8_t scan[] = { 0xFF, 0xDA, 0, 12, 3, 1, 0, 2, 0, 3, 0, 0, 63, 0 };
    const uint32_t columns = (width + 15) / 16, rows = (height + 15) / 16;
    s_big_size = 0;
    add_number(0xFFD8FFDB, 4);
    add_number(67, 2);
    add_byte(0);
    for (int i = 0; i < 64; ++i) {
        add_byte(8);
    }
    add_number(0xFFC4, 2); /* DC: sizes 0 to 11 as four bits each; AC: only "end of block" */
    add_number(2 + 17 + 12 + 17 + 1, 2);
    add_bytes("\0\0\0\0\x0c\0\0\0\0\0\0\0\0\0\0\0\0", 17);
    add_bytes("\0\1\2\3\4\5\6\7\x08\x09\x0a\x0b", 12);
    add_bytes("\x10\1\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0", 17);
    add_byte(0);
    add_number(progressive ? 0xFFC2 : 0xFFC0, 2);
    add_number(2 + sizeof(frame), 2);
    add_byte(frame[0]);
    add_number(height, 2);
    add_number(width, 2);
    add_bytes(frame + 5, sizeof(frame) - 5);
    add_bytes(scan, sizeof(scan));
    if (progressive) {
        s_big[s_big_size - 2] = 0;
    }

    s_bit_count = 0;
    int before = 0;
    for (uint32_t my = 0; my < rows; ++my) {
        for (uint32_t mx = 0; mx < columns; ++mx) {
            for (uint32_t i = 0; i < 6; ++i) {
                int level = i > 3 ? 0 : (int)((2 * mx + (i & 1)) * 256 / (2 * columns)) - 128;
                int difference = i > 3 ? 0 : level - before, length = 0;
                before = i > 3 ? before : level;
                while (abs(difference) >> length) {
                    length++;
                }
                add_bits((uint32_t)length, 4);
                add_bits((uint32_t)(difference < 0 ? difference - 1 : difference), length);
                add_bits(0, progressive ? 0 : 1);
            }
        }
    }
    add_bits(127, 7);
    add_number(0xFFD9, 2);
}

static void check_ramp(int size, const char *name) {
    for (int x = 0; x < 32; x += 4) {
        int level = (2 * x + 4) * 255 / 64;
        ASSERT_COLOUR(level, level, level, 6, area(size, x, 0, x + 4, 4), name);
        ASSERT_COLOUR(level, level, level, 6, area(size, x, 28, x + 4, 32), name);
    }
}

static void test_big_pictures(void) {
    static const int sizes[] = { 100, 140, 240 };
    for (int s = 0; s < 3; ++s) {
        make_jpeg(4000, 4000, false);
        TEST_ASSERT_EQUAL(IMAGE_OK, decode(s_big, s_big_size, sizes[s]));
        check_ramp(sizes[s], "baseline");
        make_jpeg(1600, 1600, true);
        TEST_ASSERT_EQUAL(IMAGE_OK, decode(s_big, s_big_size, sizes[s]));
        check_ramp(sizes[s], "progressive");
        make_jpeg(4000, 4000, true); /* has to add blocks together */
        TEST_ASSERT_EQUAL(IMAGE_OK, decode(s_big, s_big_size, sizes[s]));
        check_ramp(sizes[s], "progressive, 4000 pixels");
        make_png(1600, 1600, 0, 255);
        TEST_ASSERT_EQUAL(IMAGE_OK, decode(s_big, s_big_size, sizes[s]));
        check_ramp(sizes[s], "png");
    }
}

static void test_a_wide_picture_is_cropped_in_the_middle(void) {
    make_png(8000, 300, 0, 255);
    TEST_ASSERT_EQUAL(IMAGE_OK, decode(s_big, s_big_size, 100));
    ASSERT_COLOUR(127, 127, 127, 2, area(100, 0, 0, 32, 32), "wide");
    make_jpeg(6400, 160, false);
    TEST_ASSERT_EQUAL(IMAGE_OK, decode(s_big, s_big_size, 100));
    ASSERT_COLOUR(127, 127, 127, 4, area(100, 0, 0, 32, 32), "wide");
}

static void test_dither(void) {
    make_png(150, 150, 0, 0);
    TEST_ASSERT_EQUAL(IMAGE_OK, decode(s_big, s_big_size, 140));
    TEST_ASSERT_EACH_EQUAL_HEX16(0x0000, s_out, 140 * 140);
    make_png(150, 150, 255, 255);
    TEST_ASSERT_EQUAL(IMAGE_OK, decode(s_big, s_big_size, 140));
    TEST_ASSERT_EACH_EQUAL_HEX16(0xFFFF, s_out, 140 * 140);

    /* In between, only the two nearest levels, in the right proportion. */
    for (int level = 1; level < 255; level += 23) {
        make_png(150, 150, level, level);
        TEST_ASSERT_EQUAL(IMAGE_OK, decode(s_big, s_big_size, 140));
        ASSERT_COLOUR(level, level, level, 1, area(140, 0, 0, 32, 32), "dither");
        for (int i = 0; i < 140 * 140; ++i) {
            TEST_ASSERT_TRUE(s_out[i] >> 11 == level * 31 / 255 || s_out[i] >> 11 == level * 31 / 255 + 1);
        }
    }
}

/* --- What can go wrong ------------------------------------------------ */

/* Change the byte `offset` after the first `marker`. */
static ImageResult decode_changed(const uint8_t *data, size_t bytes, const char *marker,
                                  size_t offset, uint8_t value) {
    static uint8_t copy[1000];
    memcpy(copy, data, bytes);
    for (size_t i = 0; i + offset < bytes; ++i) {
        if (memcmp(copy + i, marker, strlen(marker)) == 0) {
            copy[i + offset] = value;
            return decode(copy, bytes, 100);
        }
    }
    TEST_FAIL_MESSAGE(marker);
    return IMAGE_OK;
}

static void test_what_is_not_supported(void) {
    TEST_ASSERT_EQUAL(IMAGE_UNSUPPORTED, /* arithmetic coding */
                      decode_changed(baseline_jpg, sizeof(baseline_jpg), "\xFF\xC0", 1, 0xC9));
    TEST_ASSERT_EQUAL(IMAGE_UNSUPPORTED, /* 12 bits */
                      decode_changed(baseline_jpg, sizeof(baseline_jpg), "\xFF\xC0", 4, 12));
    TEST_ASSERT_EQUAL(IMAGE_UNSUPPORTED, /* interlaced */
                      decode_changed(rgb_png, sizeof(rgb_png), "IHDR", 16, 1));
}

static void test_not_a_picture(void) {
    static const char text[] = "This is not a picture, and never was.";
    TEST_ASSERT_EQUAL(IMAGE_CORRUPT, decode((const uint8_t *)text, sizeof(text), 100));
    TEST_ASSERT_EQUAL(IMAGE_CORRUPT, decode((const uint8_t *)text, 0, 100));

    srand(1);
    for (int round = 0; round < 50; ++round) {
        for (size_t i = 0; i < 20000; ++i) {
            s_big[i] = (uint8_t)(rand() >> 7);
        }
        memcpy(s_big, round & 1 ? baseline_jpg : rgb_png, round & 1 ? 3 : 16);
        TEST_ASSERT_NOT_EQUAL(IMAGE_OK, decode(s_big, 20000, 100));
    }
}

static void test_can_be_stopped(void) {
    for (size_t i = 0; i < FILE_COUNT; ++i) {
        ImageResult result = IMAGE_STOPPED;
        for (int polls = 0; result == IMAGE_STOPPED; ++polls) {
            TEST_ASSERT_TRUE(polls < 1000);
            result = decode_with((Memory){ s_files[i].data, s_files[i].size, 0, polls }, 100,
                                 IMAGE_WORK_BYTES);
            TEST_ASSERT_TRUE(polls > 0 || result == IMAGE_STOPPED);
        }
        TEST_ASSERT_EQUAL(IMAGE_OK, result);
    }
}

static void test_little_memory(void) {
    for (size_t i = 0; i < FILE_COUNT; ++i) {
        ImageResult result = IMAGE_TOO_LARGE;
        for (size_t bytes = 0; bytes <= 80000; bytes += 264) {
            Memory memory = { s_files[i].data, s_files[i].size, 0, -1 };
            ImageResult next = decode_with(memory, 100, bytes);
            /* Once it fits, it keeps fitting. */
            TEST_ASSERT_TRUE(next == IMAGE_OK || (next == IMAGE_TOO_LARGE && result == next));
            result = next;
        }
        /* With the least that will do it may be less sharp, but not here. */
        TEST_ASSERT_EQUAL(IMAGE_OK, result);
        check_picture(100, s_files[i].name);
    }
}

static void test_cut_off_anywhere(void) {
    for (size_t i = 0; i < FILE_COUNT; ++i) {
        bool shown = false;
        for (size_t bytes = 0; bytes <= s_files[i].size; ++bytes) {
            ImageResult result = decode(s_files[i].data, bytes, 24);
            /* As soon as there is something to show, it is shown. */
            TEST_ASSERT_EQUAL_MESSAGE(shown || result == IMAGE_OK ? IMAGE_OK : IMAGE_CORRUPT, result,
                                      s_files[i].name);
            shown = result == IMAGE_OK;
        }
        TEST_ASSERT_TRUE(shown);
    }
    /* The top half is there, and the rest is plain. */
    TEST_ASSERT_EQUAL(IMAGE_OK, decode(baseline_jpg, sizeof(baseline_jpg) - 60, 32));
    ASSERT_COLOUR(220, 30, 30, 10, area(32, 4, 4, 12, 12), "cut off");
    ASSERT_COLOUR(128, 128, 128, 4, area(32, 20, 24, 28, 30), "cut off");
}

static void test_random_damage(void) {
    static uint8_t copy[1000];
    srand(2);
    for (size_t i = 0; i < FILE_COUNT; ++i) {
        for (int round = 0; round < 3000; ++round) {
            memcpy(copy, s_files[i].data, s_files[i].size);
            for (int changes = 1 + rand() % 4; changes > 0; --changes) {
                copy[(size_t)rand() % s_files[i].size] = (uint8_t)(rand() >> 7);
            }
            /* Any result will do; the sanitizers and guards look for the rest. */
            size_t work = round % 4 ? IMAGE_WORK_BYTES : 20000u + (size_t)(rand() % 40000) / 8 * 8;
            (void)decode_with((Memory){ copy, s_files[i].size, 0, 200 }, 1 + rand() % 150, work);
        }
    }
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_the_same_picture_in_every_format);
    RUN_TEST(test_the_order_of_the_scans_makes_no_difference);
    RUN_TEST(test_big_pictures);
    RUN_TEST(test_a_wide_picture_is_cropped_in_the_middle);
    RUN_TEST(test_dither);
    RUN_TEST(test_what_is_not_supported);
    RUN_TEST(test_not_a_picture);
    RUN_TEST(test_can_be_stopped);
    RUN_TEST(test_little_memory);
    RUN_TEST(test_cut_off_anywhere);
    RUN_TEST(test_random_damage);
    return UNITY_END();
}
