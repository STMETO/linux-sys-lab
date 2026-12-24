#include "codec.h"

/* 真实文件名：libcodec.so.1.0.0，内嵌 DT_SONAME = libcodec.so.1 */
const char *codec_version(void)
{
    return "1.0.0 (from deploy/lib)";
}

int codec_encode(int x)
{
    /* v1.0.0 初始算法 */
    return x * 10 + 1;
}
