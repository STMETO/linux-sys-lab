#include "plugin_api.h"
#include <ctype.h>
#include <stdio.h>

/* 跨 .c 文件引用同插件内部的辅助函数（来自 plugin_helper.c） */
extern int helper_count_letters(const char *s);

/* 本文件独享的辅助函数：使用 static 直接限制在当前编译单元内 */
static char to_upper_ascii(char ch)
{
    return (char)toupper((unsigned char)ch);
}

SYSLAB_API const char *plugin_name(void)
{
    return "upper-plugin (v1)";
}

SYSLAB_API int plugin_process(const char *input, char *out, size_t out_size)
{
    char buf[128];
    size_t i = 0;
    for (; input[i] != '\0' && i + 1 < sizeof(buf); i++) {
        buf[i] = to_upper_ascii(input[i]);
    }
    buf[i] = '\0';

    /* 调用同库内另一个 .c 文件的辅助函数：
     *   - 默认可见性下会经由 PLT 间接调用（允许符号抢占）
     *   - 开启 -fvisibility=hidden 后直接库内相对调用，彻底跳过 PLT */
    int letters = helper_count_letters(buf);
    return snprintf(out, out_size, "%s (letters=%d)", buf, letters);
}
