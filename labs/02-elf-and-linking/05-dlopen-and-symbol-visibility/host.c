#include "plugin_api.h"
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

/* 封装一个带完整 dlerror() 检查的符号查找辅助函数 */
static void *lookup_symbol(void *handle, const char *sym_name)
{
    /* 1. 先清空可能残留的旧错误 */
    dlerror();

    /* 2. 按符号名在插件的 .dynsym 中查找地址 */
    void *sym = dlsym(handle, sym_name);

    /* 3. 通过 dlerror() 判断是否真的出错（比仅检查 sym == NULL 更严谨） */
    const char *err = dlerror();
    if (err != NULL) {
        fprintf(stderr, "[host] dlsym(\"%s\") failed: %s\n", sym_name, err);
        return NULL;
    }
    return sym;
}

int main(int argc, char *argv[])
{
    int probe_internal = 0;
    int arg_idx = 1;

    /* 可选参数 --probe：尝试通过 dlsym 探测内部函数 helper_count_letters 是否泄漏 */
    if (argc >= 2 && strcmp(argv[1], "--probe") == 0) {
        probe_internal = 1;
        arg_idx = 2;
    }

    if (argc - arg_idx < 2) {
        fprintf(stderr, "Usage: %s [--probe] <plugin.so> <text>\n", argv[0]);
        return 1;
    }

    const char *plugin_path = argv[arg_idx];
    const char *input_text  = argv[arg_idx + 1];

    /* 1. 运行时按需加载插件：
     *    RTLD_NOW   : 加载时立即解析插件内所有符号，避免运行到一半才暴露缺符号错误
     *    RTLD_LOCAL : 默认隔离策略，不把插件符号暴露进全局查找空间，防止多插件冲突 */
    void *handle = dlopen(plugin_path, RTLD_NOW | RTLD_LOCAL);
    if (handle == NULL) {
        fprintf(stderr, "[host] dlopen(\"%s\") failed: %s\n", plugin_path, dlerror());
        return 1;
    }
    printf("[host] loaded plugin : %s\n", plugin_path);

    /* 2. 按字符串查找约定的两个公开接口符号 */
    plugin_name_fn get_name = (plugin_name_fn)lookup_symbol(handle, "plugin_name");
    plugin_process_fn process = (plugin_process_fn)lookup_symbol(handle, "plugin_process");
    if (get_name == NULL || process == NULL) {
        dlclose(handle);
        return 1;
    }

    /* 3. 通过函数指针调用插件逻辑 */
    char output[256];
    process(input_text, output, sizeof(output));
    printf("[host] plugin name   : %s\n", get_name());
    printf("[host] input         : %s\n", input_text);
    printf("[host] output        : %s\n", output);

    /* 4. 如果开启 --probe，验证内部函数 helper_count_letters 能否被外部 dlsym 查到 */
    if (probe_internal) {
        typedef int (*helper_fn)(const char *);
        helper_fn leaked = (helper_fn)lookup_symbol(handle, "helper_count_letters");
        if (leaked != NULL) {
            printf("[host] [LEAKED!] helper_count_letters(\"%s\") = %d\n",
                   input_text, leaked(input_text));
        } else {
            printf("[host] [HIDDEN]  helper_count_letters is hidden from external dlsym()\n");
        }
    }

    /* 5. 减少插件引用计数（归零且无其他引用时，由动态链接器卸载该 .so） */
    if (dlclose(handle) != 0) {
        fprintf(stderr, "[host] dlclose failed: %s\n", dlerror());
        return 1;
    }
    printf("[host] unloaded plugin\n");
    return 0;
}
