#include "codec.h"
#include <stdio.h>
#include <string.h>

int codec_encode(const char *payload, struct CodecFrame *out_frame) {
    if (!payload || !out_frame) {
        return -1;
    }

    size_t len = strlen(payload);
    core_crc_t crc = core_checksum(payload, len);

    /* snprintf 返回“原本想写入的字符数”，若 >= 缓冲区长度则说明发生了截断 */
    int written = snprintf(out_frame->text, sizeof(out_frame->text),
                           "PAYLOAD:%s|CRC=%08x", payload, crc);
    if (written < 0 || (size_t)written >= sizeof(out_frame->text)) {
        return -1;
    }

    out_frame->crc = crc;
    core_log("codec", "encoded frame via syslab::core");
    return written;
}
