#include "codec.h" /* 调用编解码模块 */
#include "core.h"  /* 调用基础日志模块 */
#include <stdio.h> /* printf */

int main(void) {
    char frame[128];

    core_log("app", "starting multi-module demo");
    if (codec_encode("sensor-ok", frame, sizeof(frame)) < 0) {
        core_log("app", "encode failed");
        return 1;
    }

    printf("Output frame: %s\n", frame);
    return 0;
}
