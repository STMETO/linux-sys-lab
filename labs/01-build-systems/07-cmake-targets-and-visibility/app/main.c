#include "codec.h" /* 只需包含 codec.h，它会间接引入 core.h 与 common_defs.h */
#include <stdio.h> /* printf */

int main(void) {
    struct CodecFrame frame;

    /* 直接调用经由 syslab::codec PUBLIC 传递过来的 core_log() */
    core_log("app", "starting CMake multi-target demo");

    if (codec_encode("sensor-ok", &frame) < 0) {
        core_log("app", "encode failed");
        return 1;
    }

    printf("Output frame : %s\n", frame.text);
    printf("Frame CRC    : 0x%08x\n", frame.crc);
    return 0;
}
