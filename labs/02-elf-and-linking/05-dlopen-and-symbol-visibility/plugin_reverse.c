#include "plugin_api.h"
#include <string.h>

/* 第二个插件：把输入字符串反转，用于演示宿主程序不重新编译即可动态切换不同插件 */
SYSLAB_API const char *plugin_name(void)
{
    return "reverse-plugin (v1)";
}

SYSLAB_API int plugin_process(const char *input, char *out, size_t out_size)
{
    size_t len = strlen(input);
    if (out_size == 0) {
        return 0;
    }
    if (len >= out_size) {
        len = out_size - 1;
    }
    for (size_t i = 0; i < len; i++) {
        out[i] = input[len - 1 - i];
    }
    out[len] = '\0';
    return (int)len;
}
