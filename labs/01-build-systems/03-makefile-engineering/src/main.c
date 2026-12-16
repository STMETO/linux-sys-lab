#include "lab_utils.h"
#include <assert.h> /* assert：在 Release 模式（定义 NDEBUG）下会被编译期移除 */
#include <stdio.h>  /* printf */
#include <string.h> /* strlen */

int main(void) {
    char msg[] = "linux-sys-lab-v2";

    /* 在 Debug 模式下验证断言生效；Release 模式下 -DNDEBUG 会禁用 assert */
    assert(msg[0] != '\0');

    size_t changed = str_to_upper(msg);
    uint32_t sum = fnv1a_checksum(msg, strlen(msg));

#if defined(__aarch64__)
    const char *arch = "aarch64";
#elif defined(__x86_64__)
    const char *arch = "x86_64";
#else
    const char *arch = "unknown";
#endif

#ifdef NDEBUG
    const char *mode = "release (NDEBUG)";
#else
    const char *mode = "debug/asan";
#endif

    printf("Arch     : %s\n", arch);
    printf("Mode     : %s\n", mode);
    printf("Upper    : %s (changed %zu chars)\n", msg, changed);
    printf("Checksum : 0x%08x\n", sum);
    return 0;
}
