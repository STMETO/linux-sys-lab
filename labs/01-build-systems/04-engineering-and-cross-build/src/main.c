#include "lab_utils.h"
#include <assert.h> /* assert：仅在未定义 NDEBUG 时生效；Release 模式的 -DNDEBUG 会将其移除 */
#include <stdio.h>  /* printf */
#include <string.h> /* strlen */

int main(void) {
    char msg[] = "linux-sys-lab-v2";
    int samples[] = {3, 4, 5, 6};

    /* 断言校验：在 debug/asan 模式下运行期有效；在 release 模式（-DNDEBUG）下被预处理器移除 */
    assert(msg[0] != '\0');

    size_t changed = str_to_upper(msg);
    uint32_t sum = fnv1a_checksum(msg, strlen(msg));
    double rms = calc_rms(samples, sizeof(samples) / sizeof(samples[0]));

    /* 根据编译器预定义宏识别目标 CPU 架构 */
#if defined(__aarch64__)
    const char *arch = "aarch64";
#elif defined(__x86_64__)
    const char *arch = "x86_64";
#else
    const char *arch = "unknown";
#endif

    /* 根据预处理器宏 NDEBUG 判断当前是否处于 Release 构建 */
#ifdef NDEBUG
    const char *mode = "release (NDEBUG defined)";
#else
    const char *mode = "debug/asan (assert enabled)";
#endif

    printf("Arch     : %s\n", arch);
    printf("Mode     : %s\n", mode);
    printf("Upper    : %s (changed %zu chars)\n", msg, changed);
    printf("Checksum : 0x%08x\n", sum);
    printf("RMS      : %.4f\n", rms);
    return 0;
}
