#include "core.h"

/* 校验和独立成一个编译单元（checksum.o），只由 codec 模块调用 */
uint32_t core_checksum(const char *data, size_t len) {
    uint32_t sum = 0;
    for (size_t i = 0; i < len; i++) {
        sum = (sum * 31u) + (unsigned char)data[i];
    }
    return sum;
}
