#include "format.h"   /* 声明 print_result */
#include "math_ops.h" /* 声明 add_int、mul_int */

int main(void) {
    int x = 6;
    int y = 7;

    /* 调用 math_ops.c 中的函数计算，并交给 format.c 格式化输出 */
    print_result("+", x, y, add_int(x, y));
    print_result("*", x, y, mul_int(x, y));
    return 0;
}
