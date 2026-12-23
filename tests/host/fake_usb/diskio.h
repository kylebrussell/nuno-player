#ifndef FAKE_DISKIO_H
#define FAKE_DISKIO_H

#include <stdint.h>

typedef uint8_t BYTE;
typedef uint32_t LBA_t;
typedef unsigned int UINT;
typedef uint8_t DSTATUS;
typedef enum { RES_OK, RES_ERROR, RES_NOTRDY, RES_PARERR } DRESULT;

#define STA_NOINIT  1u
#define STA_NODISK  2u
#define STA_PROTECT 4u
#define CTRL_SYNC   0u

#endif
