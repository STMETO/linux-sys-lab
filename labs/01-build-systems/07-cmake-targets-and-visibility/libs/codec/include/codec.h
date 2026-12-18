#ifndef SYSLAB_CODEC_H
#define SYSLAB_CODEC_H

#include "common_defs.h" /* 公开接口依赖公共常量 */
#include "core.h"        /* 公开接口用到了 core_crc_t，因此 codec 对 core 必须是 PUBLIC 依赖！ */
#include <stddef.h>

/* 封装一帧编码结果，包含格式化文本与校验和 */
struct CodecFrame {
    char text[SYSLAB_MAX_FRAME_LEN];
    core_crc_t crc;
};

/* 将负载编码写入 out_frame，成功返回写入字节数，失败返回 -1 */
int codec_encode(const char *payload, struct CodecFrame *out_frame);

#endif /* SYSLAB_CODEC_H */
