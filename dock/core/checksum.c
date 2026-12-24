#include "checksum.h"

/* Four bytes at a time. */
uint32_t Crc32(uint32_t crc, const void *data, size_t size) {
    static uint32_t table[4][256];
    if (table[0][1] == 0u) {
        for (uint32_t i = 0; i < 256u; i++) {
            uint32_t value = i;
            for (unsigned bit = 0; bit < 8u; bit++) {
                value = value >> 1 ^ (value & 1u ? 0xEDB88320u : 0u);
            }
            table[0][i] = value;
        }
        for (uint32_t i = 0; i < 256u; i++) {
            for (unsigned t = 1; t < 4u; t++) {
                table[t][i] = table[t - 1u][i] >> 8 ^ table[0][table[t - 1u][i] & 0xFFu];
            }
        }
    }
    const uint8_t *p = data;
    crc = ~crc;
    for (; size >= 4u; size -= 4u, p += 4) {
        crc ^= (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
        crc = table[3][crc & 0xFFu] ^ table[2][crc >> 8 & 0xFFu] ^ table[1][crc >> 16 & 0xFFu] ^ table[0][crc >> 24];
    }
    for (; size > 0u; size--) {
        crc = crc >> 8 ^ table[0][(crc ^ *p++) & 0xFFu];
    }
    return ~crc;
}

void AccurateRip_Start(AccurateRipSum *sum, uint32_t sectors, bool first_track, bool last_track) {
    uint32_t total = sectors * SECTOR_SAMPLES, edge = 5u * SECTOR_SAMPLES;
    *sum = (AccurateRipSum){
        .position = 1u,
        .from = first_track ? edge : 1u,
        .to = !last_track ? total : total > edge ? total - edge : 0u,
    };
}

void AccurateRip_Add(AccurateRipSum *sum, const uint8_t *pcm, uint32_t samples) {
    for (uint32_t i = 0; i < samples; i++, pcm += 4) {
        uint32_t at = sum->position++;
        if (at < sum->from || at > sum->to) {
            continue;
        }
        uint32_t value = (uint32_t)pcm[0] | (uint32_t)pcm[1] << 8 | (uint32_t)pcm[2] << 16 | (uint32_t)pcm[3] << 24;
        uint64_t product = (uint64_t)value * at;
        sum->v1 += (uint32_t)product;
        sum->v2 += (uint32_t)product + (uint32_t)(product >> 32);
    }
}
