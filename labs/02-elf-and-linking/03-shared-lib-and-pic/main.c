#include "calc.h"
#include <stdio.h>

int main(void)
{
    /* 第 1 次调用动态库函数：
     *   在延迟绑定模式下，会先经由 PLT 进入动态链接器解析 scale_add 地址并回填 .got.plt */
    int r1 = scale_add(3, 5);

    /* 第 2 次调用动态库函数：
     *   .got.plt 槽位已经填好真实地址，PLT 跳板直接跳转到 libcalc.so 中的 scale_add */
    int r2 = scale_add(4, 2);

    printf("first  call: scale_add(3, 5) = %d\n", r1);
    printf("second call: scale_add(4, 2) = %d\n", r2);
    return 0;
}
