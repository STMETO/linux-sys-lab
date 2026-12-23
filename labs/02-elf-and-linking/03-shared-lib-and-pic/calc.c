#include "calc.h"

/* 1. 仅限本文件内部可见的静态变量（落在 libcalc.so 的 .data 节）
 *    外部模块无法抢占该符号，开启 -fPIC 后编译器可直接用 RIP 相对偏移访问，无需经过 GOT */
static int s_bias = 1;

/* 2. 默认可见的全局导出变量（落在 libcalc.so 的 .data 节）
 *    ELF 默认允许主程序或其他先加载的动态库用同名符号抢占它，
 *    因此开启 -fPIC 时必须通过 GOT 间接寻址；关闭 PIC (-fno-pic) 时链接成 .so 会报错 */
int g_scale = 10;

int scale_add(int base, int delta)
{
    return base * g_scale + delta + s_bias;
}
