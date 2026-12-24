#include "codec_v2.h"

/* 真实文件名：libcodec.so.2.0.0，内嵌 DT_SONAME = libcodec.so.2 */
const char *codec_version(void)
{
    return "2.0.0 (ABI v2 in deploy/lib)";
}

int codec_encode(int x, int key)
{
    return x * 10 + key;
}
