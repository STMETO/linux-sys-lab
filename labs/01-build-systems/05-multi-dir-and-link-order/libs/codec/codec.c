#include "codec.h"
#include "core.h"   /* 依赖底层 core 库提供的 core_checksum() 与 core_log() */
#include <stdio.h>  /* snprintf */
#include <string.h> /* strlen */

int codec_encode(const char *payload, char *out, size_t out_size) {
    if (!payload || !out || out_size == 0) {
        return -1;
    }

    /* 调用 libcore.a(checksum.o) 中的 core_checksum() */
    uint32_t crc = core_checksum(payload, strlen(payload));
    core_log("codec", "encoded frame using core_checksum");

    return snprintf(out, out_size, "PAYLOAD:%s|CRC=%08x", payload, crc);
}
