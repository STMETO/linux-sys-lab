#include "calc.h"

/* 同名强符号（GLOBAL T）：与 calc.o 一起链接时自动覆盖 weak 版 board_name() */
const char *board_name(void)
{
    return "rk3566-tspi";
}
