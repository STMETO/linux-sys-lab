#include "syslab/codec.h"
#include <string.h>
#include <zlib.h> /* 仅在 .c 内部使用 zlib，不暴露在公开头文件中，因此对 ZLIB 用 PRIVATE 链接 */

uint32_t syslab_crc32(const void *data, size_t len) {
    if (!data && len > 0) {
        return 0;
    }
    uLong crc = crc32(0L, Z_NULL, 0);
    return (uint32_t)crc32(crc, (const Bytef *)data, (uInt)len);
}

int syslab_compress_text(const char *src, unsigned char *dst, size_t *dst_len) {
    if (!src || !dst || !dst_len) {
        return -1;
    }

    size_t src_len = strlen(src);
    uLongf out_len = (uLongf)(*dst_len);
    int rc = compress((Bytef *)dst, &out_len, (const Bytef *)src, (uLong)src_len);
    if (rc != Z_OK) {
        return -1;
    }

    *dst_len = (size_t)out_len;
    syslab_log("codec", "compressed payload with system zlib");
    return 0;
}

int syslab_decompress_text(const unsigned char *src, size_t src_len,
                           char *dst, size_t *dst_len) {
    if (!src || !dst || !dst_len || *dst_len == 0) {
        return -1;
    }

    uLongf out_len = (uLongf)(*dst_len - 1);
    int rc = uncompress((Bytef *)dst, &out_len, (const Bytef *)src, (uLong)src_len);
    if (rc != Z_OK) {
        return -1;
    }

    dst[out_len] = '\0';
    *dst_len = (size_t)out_len;
    return 0;
}
