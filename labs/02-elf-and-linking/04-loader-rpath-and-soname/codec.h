#ifndef SYSLAB_CODEC_V1_H
#define SYSLAB_CODEC_V1_H

/* ABI v1 公开接口（对应 SONAME：libcodec.so.1） */
const char *codec_version(void);

/* v1 编码函数：接收 1 个参数 x */
int codec_encode(int x);

#endif /* SYSLAB_CODEC_V1_H */
