#ifndef SYSLAB_CODEC_H
#define SYSLAB_CODEC_H

#include "common_defs.h" /* 公开结构体使用 SYSLAB_MAX_FRAME_LEN */
#include "core.h"        /* 公开结构体使用 core_crc_t */
#include <stddef.h>

/* 封装一帧编码结果，包含格式化文本与校验和 */
struct CodecFrame {
    char text[SYSLAB_MAX_FRAME_LEN];
    core_crc_t crc;
};

/* 将负载编码写入 out_frame；输入为空或超出缓冲区容量时返回 -1 */
int codec_encode(const char *payload, struct CodecFrame *out_frame);

#endif /* SYSLAB_CODEC_H */
