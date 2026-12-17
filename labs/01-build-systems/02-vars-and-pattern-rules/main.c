#include "format.h"   /* 引入 print_result 声明 */
#include "math_ops.h" /* 引入 add_int、mul_int 声明 */

int main(void) {
    int x = 6;
    int y = 7;

    /* 调用 math_ops.c 计算，再交由 format.c 打印结果 */
    print_result("+", x, y, add_int(x, y));
    print_result("*", x, y, mul_int(x, y));
    return 0;
}
