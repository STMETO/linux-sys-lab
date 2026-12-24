#ifndef SYSLAB_PLUGIN_API_H
#define SYSLAB_PLUGIN_API_H

#include <stddef.h>

/* 导出宏（白名单模式）：
 *   当编译插件开启 -fvisibility=hidden 时，所有未标记的符号默认对外隐藏；
 *   只有显式加上 SYSLAB_API 的公开接口才会进入动态符号表 .dynsym */
#if defined(__GNUC__) || defined(__clang__)
#  define SYSLAB_API __attribute__((visibility("default")))
#else
#  define SYSLAB_API
#endif

/* 统一插件接口契约（宿主程序通过 dlsym 按这两个符号名查找函数） */
typedef const char *(*plugin_name_fn)(void);
typedef int (*plugin_process_fn)(const char *input, char *out, size_t out_size);

/* 插件需要实现的公开接口 */
SYSLAB_API const char *plugin_name(void);
SYSLAB_API int plugin_process(const char *input, char *out, size_t out_size);

#endif /* SYSLAB_PLUGIN_API_H */
