#include "calc.h"

/* static 全局变量：LOCAL 绑定（nm 显示小写 d），对外完全不可见 */
static int secret_bias = 5;

/* static 内部辅助函数：LOCAL 绑定（nm 显示小写 t），不导出给其他 .o */
static int internal_add(int a, int b)
{
    return a + b;
}

/* 普通全局变量：GLOBAL 强符号（nm 显示大写 D），落在 .data */
int global_factor = 10;

/* 普通全局函数：GLOBAL 强符号（nm 显示大写 T），落在 .text */
int compute(int x)
{
    return internal_add(x * global_factor, secret_bias);
}

/* 弱符号默认实现（nm 显示大写 W）：若链接了同名强符号，此实现会被静默替换 */
__attribute__((weak)) const char *board_name(void)
{
    return "generic-board";
}
