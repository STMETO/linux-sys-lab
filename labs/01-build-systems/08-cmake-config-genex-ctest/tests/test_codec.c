#include "codec.h"
#include <stdio.h>
#include <string.h>

/* 轻量断言宏：失败时打印具体行号与表达式，返回非零状态码让 CTest 判定为 Failed */
#define EXPECT_TRUE(cond)                                                     \
    do {                                                                      \
        if (!(cond)) {                                                        \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);   \
            return 1;                                                         \
        }                                                                     \
    } while (0)

int main(void) {
    /* 用例 1：验证基础校验和算法的确定性 */
    core_crc_t crc = core_checksum("sensor-ok", strlen("sensor-ok"));
    EXPECT_TRUE(crc == 0x1c1010cfU);

    /* 用例 2：验证正常负载编码结果与返回值 */
    struct CodecFrame frame;
    int written = codec_encode("sensor-ok", &frame);
    EXPECT_TRUE(written > 0);
    EXPECT_TRUE(frame.crc == 0x1c1010cfU);
    EXPECT_TRUE(strcmp(frame.text, "PAYLOAD:sensor-ok|CRC=1c1010cf") == 0);

    /* 用例 3：验证空指针防御 */
    EXPECT_TRUE(codec_encode(NULL, &frame) == -1);
    EXPECT_TRUE(codec_encode("ok", NULL) == -1);

    /* 用例 4：验证超长负载（超过 SYSLAB_MAX_FRAME_LEN）返回截断错误 */
    char huge[SYSLAB_MAX_FRAME_LEN + 32];
    memset(huge, 'A', sizeof(huge) - 1);
    huge[sizeof(huge) - 1] = '\0';
    EXPECT_TRUE(codec_encode(huge, &frame) == -1);

    printf("All 4 unit assertions passed!\n");
    return 0;
}
