#include "codec.h"

/* 真实文件名：libcodec.so.1.1.0，内嵌 DT_SONAME 仍为 libcodec.so.1
 * 函数签名与 ABI 完全兼容 v1.0.0，只更新了内部算法实现（用于演示免重新链接升级） */
const char *codec_version(void)
{
    return "1.1.0 (upgraded in deploy/lib)";
}

int codec_encode(int x)
{
    /* v1.1.0 升级后的算法，接口不变，老程序无需重编，新启动即可生效 */
    return x * 10 + 2;
}
