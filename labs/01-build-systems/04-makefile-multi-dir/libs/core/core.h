#ifndef LAB_CORE_H
#define LAB_CORE_H

#include <stddef.h> /* size_t */
#include <stdint.h> /* uint32_t */

/* 基础模块（被依赖方）：计算简单累加校验和 */
uint32_t core_checksum(const char *data, size_t len);

/* 基础日志打印函数 */
void core_log(const char *tag, const char *msg);

#endif /* LAB_CORE_H */
