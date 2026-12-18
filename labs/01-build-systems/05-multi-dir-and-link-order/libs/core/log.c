#include "core.h"
#include <stdio.h> /* printf */

/*
 * 将日志功能放在独立源文件 log.c 中，编译后成为 libcore.a 里的 log.o 成员。
 * 这样在链接实验里可以清楚看到：即使 main.o 引用了 core_log() 并提取了 log.o，
 * 链接器也不会顺带提取同一个静态库里的 checksum.o。
 */
void core_log(const char *tag, const char *msg) {
    printf("[%s] %s\n", tag, msg);
}
