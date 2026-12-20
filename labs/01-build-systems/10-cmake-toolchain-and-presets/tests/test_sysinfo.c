#include "sysinfo_util.h"
#include <stdio.h>
#include <string.h>

#define EXPECT_TRUE(cond)                                                     \
    do {                                                                      \
        if (!(cond)) {                                                        \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);   \
            return 1;                                                         \
        }                                                                     \
    } while (0)

int main(void) {
    /* 验证校验和与前面实验保持一致 */
    EXPECT_TRUE(sysinfo_checksum("sensor-ok", strlen("sensor-ok")) == 0x1c1010cfU);
    /* 验证目标平台指针位宽与架构字符串非空 */
    EXPECT_TRUE(sysinfo_pointer_bits() == 64u || sysinfo_pointer_bits() == 32u);
    EXPECT_TRUE(strcmp(sysinfo_target_arch(), "unknown") != 0);

    printf("All unit assertions passed on %s!\n", sysinfo_target_arch());
    return 0;
}
