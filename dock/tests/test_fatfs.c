/* FatFs with our repairs: a folder has to survive the card being unplugged at any write. */
#include "ff.h"
#include "diskio.h"

#include "unity.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CARD  (66500u + 8192u) /* sectors: about the least that FAT32 can have with 512-byte clusters */
#define USED  (4u << 20) /* bytes: none of this gets any further */
#define SONGS 40u
#define PART  "/.nuno/new.tmp"
#define PATH_ROOM (sizeof("/Music/Album/") + FF_MAX_LFN)

static BYTE *s_card, *s_before;
static int s_writes_left; /* then the card is gone; -1 = never */
static bool s_gone;
static unsigned s_writes;
static FATFS s_volume;

DSTATUS disk_status(BYTE drive) { (void)drive; return 0; }
DSTATUS disk_initialize(BYTE drive) { (void)drive; return 0; }

DRESULT disk_read(BYTE drive, BYTE *data, LBA_t sector, UINT count) {
    (void)drive;
    if (s_gone) return RES_ERROR;
    memcpy(data, s_card + (size_t)sector * 512u, (size_t)count * 512u);
    return RES_OK;
}

DRESULT disk_write(BYTE drive, const BYTE *data, LBA_t sector, UINT count) {
    (void)drive;
    if (s_writes_left == 0) s_gone = true;
    if (s_gone) return RES_ERROR;
    if (s_writes_left > 0) s_writes_left--;
    s_writes++;
    memcpy(s_card + (size_t)sector * 512u, data, (size_t)count * 512u);
    return RES_OK;
}

DRESULT disk_ioctl(BYTE drive, BYTE command, void *value) {
    (void)drive;
    if (command == GET_SECTOR_COUNT) *(LBA_t *)value = CARD;
    if (command == GET_BLOCK_SIZE) *(DWORD *)value = 1;
    return RES_OK;
}

void setUp(void) {
    s_card = malloc(CARD * 512u);
    s_before = malloc(USED);
    s_gone = false;
    s_writes_left = -1;
}
void tearDown(void) { free(s_card); free(s_before); }

static void plug_in(void) {
    s_gone = false;
    s_writes_left = -1;
    TEST_ASSERT_EQUAL(FR_OK, f_mount(&s_volume, "", 1));
}

/* Names of different lengths, so that they straddle sectors and clusters in every way. */
static void song(unsigned i, char path[PATH_ROOM]) {
    /* After six songs there are two free slots. A maximum-length name needs another 17. */
    if (i == 6) {
        snprintf(path, PATH_ROOM, "/Music/Album/%0*u.flac", FF_MAX_LFN - 5, i);
    } else {
        snprintf(path, PATH_ROOM, "/Music/Album/%02u %.*s.flac", i, 10 + (int)(i * 7u % 50u), "A Song With A Title That Is Quite Long And Goes On And On And On");
    }
}

static void make(const char *path) {
    FIL file;
    UINT wrote;
    TEST_ASSERT_EQUAL_MESSAGE(FR_OK, f_open(&file, path, FA_CREATE_NEW | FA_WRITE), path);
    TEST_ASSERT_EQUAL(FR_OK, f_write(&file, path, 9, &wrote));
    TEST_ASSERT_EQUAL(FR_OK, f_close(&file));
}

/* Songs 0 to count - 1 are there, and nothing else but perhaps the next one. */
static bool check(unsigned count, const char *when) {
    DIR folder;
    FILINFO info;
    char path[PATH_ROOM];
    unsigned listed = 0;
    TEST_ASSERT_EQUAL_MESSAGE(FR_OK, f_opendir(&folder, "/Music/Album"), when);
    for (;;) {
        TEST_ASSERT_EQUAL_MESSAGE(FR_OK, f_readdir(&folder, &info), when);
        if (!info.fname[0]) break;
        /* Computers look no further than the size of the folder. */
        if (s_volume.fs_type == FS_EXFAT) TEST_ASSERT_LESS_OR_EQUAL_MESSAGE(folder.obj.objsize, folder.dptr, when);
        listed++;
    }
    for (unsigned i = 0; i < count; i++) {
        song(i, path);
        TEST_ASSERT_EQUAL_MESSAGE(FR_OK, f_stat(path, &info), when);
    }
    song(count, path);
    FRESULT next = f_stat(path, &info);
    TEST_ASSERT_TRUE_MESSAGE(next == FR_OK || next == FR_NO_FILE, when);
    TEST_ASSERT_EQUAL_MESSAGE(count + (next == FR_OK), listed, when);
    return next == FR_OK;
}

/* Simulate an existing folder made by a writer which allowed the primary entry
 * in the last slot. Moving all three entries together preserves the checksum. */
static BYTE *split_album_entry(void) {
    DIR music;
    FILINFO info;
    TEST_ASSERT_EQUAL(FR_OK, f_opendir(&music, "/Music"));
    BYTE *last = s_card + music.sect * 512u + 15 * 32;
    for (unsigned i = 0; i < 6; i++) TEST_ASSERT_EQUAL(FR_OK, f_readdir(&music, &info));
    TEST_ASSERT_EQUAL_STRING("Album", info.fname);
    TEST_ASSERT_EQUAL(16 * 32, music.blk_ofs);
    BYTE *next = s_card + music.sect * 512u;
    (void)f_mount(NULL, "", 0);
    memcpy(last, next, 32);
    memmove(next, next + 32, 64);
    memset(next + 64, 0, 32);
    plug_in();
    return next;
}

/* Once we have a torn stream, make sure unrelated damage cannot pass as growth. */
static bool check_torn_stream(BYTE *stream) {
    DIR album;
    TEST_ASSERT_EQUAL(FR_OK, f_opendir(&album, "/Music/Album"));
    if (album.obj.objsize == stream[24] + 256u * stream[25]) return false;

    DWORD first = album.obj.sclust;
    BYTE *link = s_card + s_volume.fatbase * 512u + first * 4;
    BYTE *bitmap = s_card + s_volume.bitbase * 512u + (first - 2) / 8;
    BYTE mask = (BYTE)(1u << ((first - 2) % 8));
    BYTE saved[4];
    memcpy(saved, link, sizeof(saved));
    memset(link, 0xFF, 4); /* A chain shorter than the proposed size. */
    plug_in();
    TEST_ASSERT_EQUAL(FR_NO_PATH, f_opendir(&album, "/Music/Album"));
    memcpy(link, saved, sizeof(saved));
    *bitmap ^= mask; /* An unallocated cluster. */
    plug_in();
    TEST_ASSERT_EQUAL(FR_NO_PATH, f_opendir(&album, "/Music/Album"));
    *bitmap ^= mask;
    stream[2] ^= 1; /* A reserved byte covered by the checksum. */
    plug_in();
    TEST_ASSERT_EQUAL(FR_NO_PATH, f_opendir(&album, "/Music/Album"));
    stream[2] ^= 1;
    plug_in();
    return true;
}

static void cut_everywhere(BYTE type, bool split) {
    static BYTE work[65536];
    MKFS_PARM format = { .fmt = type | FM_SFD, .au_size = 512 };
    srand(1);
    for (size_t i = 0; i < CARD * 512u; i++) s_card[i] = (BYTE)rand(); /* the card had other things on it */
    s_writes_left = -1;
    TEST_ASSERT_EQUAL(FR_OK, f_mkfs("", &format, work, sizeof(work)));
    plug_in();
    TEST_ASSERT_EQUAL(FR_OK, f_mkdir("/.nuno"));
    TEST_ASSERT_EQUAL(FR_OK, f_mkdir("/Music"));
    if (type == FM_EXFAT) {
        /* Leave one slot in the sector. Splitting Album's checksum and size across
         * sectors would make the whole folder disappear on a cut while it grows. */
        for (unsigned i = 0; i < 5; i++) {
            char path[32];
            snprintf(path, sizeof(path), "/Music/File%u", i);
            make(path);
        }
    }
    TEST_ASSERT_EQUAL(FR_OK, f_mkdir("/Music/Album"));
    BYTE *stream = split ? split_album_entry() : NULL;
    bool checked_torn = false;

    unsigned cuts = 0;
    for (unsigned i = 0; i < SONGS; i++) {
        char path[PATH_ROOM], other[PATH_ROOM], when[80];
        song(i, path);
        song(i + 1u, other);
        make(PART);
        (void)f_mount(NULL, "", 0);
        memcpy(s_before, s_card, USED);
        plug_in();
        s_writes = 0;
        TEST_ASSERT_EQUAL(FR_OK, f_rename(PART, path));
        for (unsigned writes = s_writes, cut = 0; cut < writes; cut++, cuts++) {
            snprintf(when, sizeof(when), "%s, song %u, after %u of %u writes", type == FM_EXFAT ? "exFAT" : "FAT32", i, cut, writes);
            memcpy(s_card, s_before, USED);
            plug_in();
            s_writes_left = (int)cut;
            (void)f_rename(PART, path);
            TEST_ASSERT_TRUE_MESSAGE(s_gone, when);
            plug_in();
            if (stream && !checked_torn) checked_torn = check_torn_stream(stream);
            if (!check(i, when)) TEST_ASSERT_EQUAL_MESSAGE(FR_OK, f_rename(PART, path), when);
            TEST_ASSERT_TRUE_MESSAGE(check(i, when), when);
            if (stream) {
                /* The retry must repair the stream on disk, even if it needed no more clusters. */
                DIR album;
                TEST_ASSERT_EQUAL_MESSAGE(FR_OK, f_opendir(&album, "/Music/Album"), when);
                TEST_ASSERT_EQUAL_MESSAGE(album.obj.objsize, stream[24] + 256u * stream[25], when);
            }
            make(other);
            plug_in();
            TEST_ASSERT_TRUE_MESSAGE(check(i + 1u, when), when);
        }
        memcpy(s_card, s_before, USED);
        plug_in();
        TEST_ASSERT_EQUAL(FR_OK, f_rename(PART, path));
    }
    (void)check(SONGS, "at the end");
    TEST_ASSERT_GREATER_THAN(SONGS * 2u, cuts);
    if (split) TEST_ASSERT_TRUE(checked_torn);
}

static void test_a_fat32_folder_survives_every_cut(void) { cut_everywhere(FM_FAT32, false); }
static void test_an_exfat_folder_survives_every_cut(void) { cut_everywhere(FM_EXFAT, false); }
static void test_a_split_exfat_folder_survives_every_cut(void) { cut_everywhere(FM_EXFAT, true); }

static void test_an_exfat_folder_can_grow_twice_for_one_name(void) {
    static BYTE work[65536];
    MKFS_PARM format = { .fmt = FM_EXFAT | FM_SFD, .au_size = 512 };
    TEST_ASSERT_EQUAL(FR_OK, f_mkfs("", &format, work, sizeof(work)));
    plug_in();
    TEST_ASSERT_EQUAL(FR_OK, f_mkdir("/Music"));
    TEST_ASSERT_EQUAL(FR_OK, f_mkdir("/Music/Album"));
    char path[PATH_ROOM];
    /* Four names of four slots each fill one sector, leaving the adjoining clusters free. */
    for (unsigned i = 0; i < 4; i++) {
        FIL file;
        snprintf(path, sizeof(path), "/Music/Album/An empty file %u.flac", i);
        TEST_ASSERT_EQUAL(FR_OK, f_open(&file, path, FA_CREATE_NEW | FA_WRITE));
        TEST_ASSERT_EQUAL(FR_OK, f_close(&file));
    }
    song(6, path);
    make(path);
    plug_in();
    DIR folder;
    TEST_ASSERT_EQUAL(FR_OK, f_opendir(&folder, "/Music/Album"));
    TEST_ASSERT_EQUAL(3 * 512, folder.obj.objsize);
    TEST_ASSERT_EQUAL(FR_OK, f_stat(path, NULL));
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_a_fat32_folder_survives_every_cut);
    RUN_TEST(test_an_exfat_folder_survives_every_cut);
    RUN_TEST(test_a_split_exfat_folder_survives_every_cut);
    RUN_TEST(test_an_exfat_folder_can_grow_twice_for_one_name);
    return UNITY_END();
}
