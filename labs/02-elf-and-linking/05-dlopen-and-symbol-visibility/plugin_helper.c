#include <ctype.h>

/* 插件内部共享辅助模块（与 plugin_upper.c 一起打包进同一个 .so）：
 *   - 因为需要被另一个 .c 文件（plugin_upper.c）调用，所以不能写成 static
 *   - 但它属于内部实现细节，不希望暴露给宿主或其他插件
 *   - 不加 -fvisibility=hidden 时会意外泄漏进 .dynsym；加上后即实现“库内可见、对外隐藏” */
int g_helper_calls = 0;

int helper_count_letters(const char *s)
{
    int count = 0;
    g_helper_calls++;
    for (const char *p = s; *p != '\0'; p++) {
        if (isalpha((unsigned char)*p)) {
            count++;
        }
    }
    return count;
}
