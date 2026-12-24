#ifndef SYSLAB_CODEC_V2_H
#define SYSLAB_CODEC_V2_H

/* ABI v2 公开接口（对应 SONAME：libcodec.so.2） */
const char *codec_version(void);

/* 破坏性 ABI 变更：参数个数从 1 个变成 2 个，必须升级主版本号（libcodec.so.2） */
int codec_encode(int x, int key);

#endif /* SYSLAB_CODEC_V2_H */
