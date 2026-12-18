#include "core.h"
#include "core_internal.h" /* 使用仅在 core 内部可见的私有头文件 */

core_crc_t core_checksum(const char *data, size_t len) {
    core_crc_t sum = 0;
    for (size_t i = 0; i < len; i++) {
        sum = (sum * CORE_HASH_MULTIPLIER) + (unsigned char)data[i];
    }
    return sum;
}
