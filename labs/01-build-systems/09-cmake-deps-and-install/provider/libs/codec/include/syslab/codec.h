#ifndef SYSLAB_CODEC_H
#define SYSLAB_CODEC_H

#include <stddef.h>
#include <stdint.h>
#include "syslab/core.h" /* 公开头文件依赖 syslab/core.h，因此 codec -> core 必须为 PUBLIC */

/* 使用系统 zlib 的标准 CRC-32 算法计算一段字节流的校验和 */
uint32_t syslab_crc32(const void *data, size_t len);

/*
 * 使用系统 zlib 压缩输入数据：
 *   dst_len 入参为 dst 缓冲区容量，成功时更新为实际压缩后字节数并返回 0；失败返回 -1。
 */
int syslab_compress_text(const char *src, unsigned char *dst, size_t *dst_len);

/*
 * 使用系统 zlib 解压数据并补 '\0' 结尾：
 *   dst_len 入参为 dst 容量（至少留 1 字节给 '\0'），成功时更新为解压后字符串长度并返回 0。
 */
int syslab_decompress_text(const unsigned char *src, size_t src_len,
                           char *dst, size_t *dst_len);

#endif /* SYSLAB_CODEC_H */
