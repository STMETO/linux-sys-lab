#ifndef LAB_UTILS_H
#define LAB_UTILS_H

#include <stddef.h> /* size_t */
#include <stdint.h> /* uint32_t */

/* 将字符串中的小写 ASCII 字母原地转为大写，返回发生转换的字符个数 */
size_t str_to_upper(char *s);

/* 计算任意内存字节序列的 32 位 FNV-1a 校验和 */
uint32_t fnv1a_checksum(const void *data, size_t len);

/* 计算整型数组的均方根（RMS），内部调用 math.h 的 sqrt()，用于演示 LDLIBS := -lm */
double calc_rms(const int *values, size_t count);

#endif /* LAB_UTILS_H */
