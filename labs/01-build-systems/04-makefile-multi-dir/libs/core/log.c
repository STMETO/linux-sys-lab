#include "core.h"
#include <stdio.h> /* printf */

/* 日志输出独立成一个编译单元（log.o），仅被引用时才从 libcore.a 中提取 */
void core_log(const char *tag, const char *msg) {
    printf("[%s] %s\n", tag, msg);
}
