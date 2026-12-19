#ifndef SYSLAB_CORE_H
#define SYSLAB_CORE_H

#include <stddef.h> /* size_t */
#include <stdint.h> /* uint32_t */

/* 对外公开的校验和类型别名 */
typedef uint32_t core_crc_t;

/* 打印带模块标签的日志（受 syslab_config.h 中的 SYSLAB_ENABLE_LOG 控制） */
void core_log(const char *tag, const char *msg);

/* 计算一段数据的滚动校验和 */
core_crc_t core_checksum(const char *data, size_t len);

#endif /* SYSLAB_CORE_H */
