#include "codec.h"

/* 放置于 deploy/alt_lib/libcodec.so.1 的备用测试库
 * 专门配合 LD_LIBRARY_PATH=./deploy/alt_lib 直观验证：
 *   - DT_RUNPATH 优先级低于 LD_LIBRARY_PATH -> 加载本库
 *   - DT_RPATH   优先级高于 LD_LIBRARY_PATH -> 仍加载 deploy/lib */
const char *codec_version(void)
{
    return "1.0.0-ALT (from deploy/alt_lib via LD_LIBRARY_PATH)";
}

int codec_encode(int x)
{
    return x * 100;
}
