#ifndef LAB_CODEC_H
#define LAB_CODEC_H

#include <stddef.h> /* size_t */

/*
 * 编解码模块（依赖 libs/core）：
 * 将原始负载封装为 "PAYLOAD:<text>|CRC=<hex>" 格式写入 out 缓冲区。
 * 返回写入的字节数，失败返回 -1。
 */
int codec_encode(const char *payload, char *out, size_t out_size);

#endif /* LAB_CODEC_H */
