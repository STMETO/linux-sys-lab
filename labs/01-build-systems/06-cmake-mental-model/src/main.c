#include "calc.h" /* 引入 add_int、mul_int、print_result */

int main(void) {
    int x = 6;
    int y = 7;

    /* 与实验 01、02 保持相同的业务逻辑，便于直观对比 Makefile 与 CMake */
    print_result("+", x, y, add_int(x, y));
    print_result("*", x, y, mul_int(x, y));
    return 0;
}
