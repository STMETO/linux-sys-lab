#include "core.h"
#include "core_internal.h"

core_crc_t core_checksum(const char *data, size_t len) {
    core_crc_t h = 0;
    for (size_t i = 0; i < len; ++i) {
        h = h * CORE_HASH_MULTIPLIER + (unsigned char)data[i];
    }
    return h;
}
