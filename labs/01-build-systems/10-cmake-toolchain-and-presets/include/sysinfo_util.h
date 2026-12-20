#ifndef SYSLAB_SYSINFO_UTIL_H
#define SYSLAB_SYSINFO_UTIL_H

#include <stddef.h>
#include <stdint.h>

/* 返回当前编译目标 CPU 架构名称（由编译器预定义宏在编译期确定） */
const char *sysinfo_target_arch(void);

/* 返回当前目标平台指针位宽（如 64 或 32） */
unsigned int sysinfo_pointer_bits(void);

/* 计算一段数据的滚动校验和 */
uint32_t sysinfo_checksum(const char *data, size_t len);

#endif /* SYSLAB_SYSINFO_UTIL_H */
