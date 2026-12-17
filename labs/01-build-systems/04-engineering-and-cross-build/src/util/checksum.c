#include "lab_utils.h"
#include <math.h> /* sqrt：数学库函数，链接阶段必须在对象文件之后传入 -lm */

uint32_t fnv1a_checksum(const void *data, size_t len) {
    const uint8_t *bytes = (const uint8_t *)data;
    /* FNV-1a 32 位哈希标准初始值与质数乘子 */
    uint32_t hash = 2166136261u;

    for (size_t i = 0; i < len; i++) {
        hash ^= bytes[i];
        hash *= 16777619u;
    }
    return hash;
}

double calc_rms(const int *values, size_t count) {
    if (!values || count == 0) {
        return 0.0;
    }

    double sum_sq = 0.0;
    for (size_t i = 0; i < count; i++) {
        double v = (double)values[i];
        sum_sq += v * v;
    }
    /* sqrt() 定义在独立数学库 libm 中（不在默认 libc 中），因此链接时需要 -lm */
    return sqrt(sum_sq / (double)count);
}
