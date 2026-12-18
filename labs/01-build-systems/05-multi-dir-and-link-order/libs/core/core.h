#ifndef LAB_CORE_H
#define LAB_CORE_H

#include <stddef.h> /* size_t */
#include <stdint.h> /* uint32_t */

/* 基础日志函数（定义在 log.c -> log.o） */
void core_log(const char *tag, const char *msg);

/* 基础滚动校验和函数（定义在 checksum.c -> checksum.o） */
uint32_t core_checksum(const char *data, size_t len);

#endif /* LAB_CORE_H */
