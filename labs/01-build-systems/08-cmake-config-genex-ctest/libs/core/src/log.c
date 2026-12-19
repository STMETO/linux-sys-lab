#include "core.h"
#include "syslab_config.h" /* 由 configure_file() 生成在 build/ 目录 */
#include <stdio.h>

void core_log(const char *tag, const char *msg) {
#if SYSLAB_ENABLE_LOG
    /* SYSLAB_ENABLE_LOG=1 时正常输出带标签的日志 */
    printf("[%s] %s\n", tag, msg);
#else
    /* 关闭日志时显式消除未使用参数警告（避免 -Wextra 报 unused parameter） */
    (void)tag;
    (void)msg;
#endif
}
