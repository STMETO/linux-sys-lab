#ifndef LAB_UTILS_H
#define LAB_UTILS_H

#include <stddef.h> /* size_t */
#include <stdint.h> /* uint32_t */

/* 将字符串中的小写 ASCII 字母原地转为大写，返回转换后的字符数量 */
size_t str_to_upper(char *s);

/* 计算一段字节数据的简单 32 位滚动校验和（FNV-1a 哈希算法） */
uint32_t fnv1a_checksum(const void *data, size_t len);

#endif /* LAB_UTILS_H */
