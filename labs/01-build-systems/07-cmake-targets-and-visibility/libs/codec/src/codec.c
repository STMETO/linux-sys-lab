#include "codec.h"
#include <stdio.h>  /* snprintf */
#include <string.h> /* strlen */

int codec_encode(const char *payload, struct CodecFrame *out_frame) {
    if (!payload || !out_frame) {
        return -1;
    }

    /* 调用底层 syslab::core 的函数计算校验和并打印日志 */
    out_frame->crc = core_checksum(payload, strlen(payload));
    core_log("codec", "encoded frame via syslab::core");

    return snprintf(out_frame->text, sizeof(out_frame->text),
                    "PAYLOAD:%s|CRC=%08x", payload, out_frame->crc);
}
