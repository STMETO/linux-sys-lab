#include "codec.h"
#include "core.h"   /* 依赖底层 core 模块提供的 core_checksum() 与 core_log() */
#include <stdio.h>  /* snprintf */
#include <string.h> /* strlen */

int codec_encode(const char *payload, char *out, size_t out_size) {
    if (!payload || !out || out_size == 0) {
        return -1;
    }

    /* 调用 libcore.a 中的符号 —— 因此链接时 libcodec.a 必须排在 libcore.a 之前 */
    uint32_t crc = core_checksum(payload, strlen(payload));
    core_log("codec", "encoded frame with core_checksum");

    return snprintf(out, out_size, "PAYLOAD:%s|CRC=%08x", payload, crc);
}
