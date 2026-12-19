#ifndef SYSLAB_CORE_H
#define SYSLAB_CORE_H

#include <stddef.h>

/* 打印带模块前缀的日志消息 */
void syslab_log(const char *tag, const char *msg);

/* 返回 syslab 库的固定标识文本 */
const char *syslab_core_banner(void);

#endif /* SYSLAB_CORE_H */
