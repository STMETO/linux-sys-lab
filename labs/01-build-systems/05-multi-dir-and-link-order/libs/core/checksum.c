#include "core.h"

/*
 * 将校验和功能放在独立源文件 checksum.c 中，编译后成为 libcore.a 里的 checksum.o 成员。
 * 在本工程中，只有上层模块 codec.c 调用了 core_checksum()，main.c 并不直接调用它。
 */
uint32_t core_checksum(const char *data, size_t len) {
    uint32_t sum = 0;
    for (size_t i = 0; i < len; i++) {
        sum = (sum * 31u) + (unsigned char)data[i];
    }
    return sum;
}
