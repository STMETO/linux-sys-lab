#include "codec.h" /* 调用编解码库 */
#include "core.h"  /* 仅调用基础库中的 core_log()，不直接调用 core_checksum() */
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
