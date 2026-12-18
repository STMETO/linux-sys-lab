#ifndef LAB_CODEC_H
#define LAB_CODEC_H

#include <stddef.h> /* size_t */

/*
 * 协议帧编码接口（依赖底层 libs/core 模块）：
 * 将原始负载字符串封装为 "PAYLOAD:<text>|CRC=<8位十六进制>" 写入 out 缓冲区。
 * 返回实际写入长度（不含 '\0'），参数无效时返回 -1。
 */
int codec_encode(const char *payload, char *out, size_t out_size);

#endif /* LAB_CODEC_H */
