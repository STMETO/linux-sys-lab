#include "lab_utils.h"

uint32_t fnv1a_checksum(const void *data, size_t len) {
    const uint8_t *bytes = (const uint8_t *)data;
    /* FNV-1a 32 位标准初始偏移量与质数 */
    uint32_t hash = 2166136261u;

    for (size_t i = 0; i < len; i++) {
        hash ^= bytes[i];
        hash *= 16777619u;
    }
    return hash;
}
