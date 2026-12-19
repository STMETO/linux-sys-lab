#include "codec.h"
#include "syslab_config.h" /* 由 syslab::codec -> PUBLIC syslab::common 自动传播而来 */
#include <stdio.h>

int main(void) {
    struct CodecFrame frame;

    printf("Version    : %s (%d.%d.%d)\n",
           SYSLAB_VERSION,
           SYSLAB_VERSION_MAJOR,
           SYSLAB_VERSION_MINOR,
           SYSLAB_VERSION_PATCH);
    printf("BuildType  : %s (DebugExtra=%d, Log=%d, ASan=%d)\n",
           SYSLAB_BUILD_TYPE,
           SYSLAB_DEBUG_EXTRA,
           SYSLAB_ENABLE_LOG,
           SYSLAB_ENABLE_ASAN);

    core_log("app", "starting configured CMake demo");

    if (codec_encode("sensor-ok", &frame) < 0) {
        core_log("app", "encode failed");
        return 1;
    }

    printf("Output frame : %s\n", frame.text);
    printf("Frame CRC    : 0x%08x\n", frame.crc);
    return 0;
}
