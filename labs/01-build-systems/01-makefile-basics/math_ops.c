#include "math_ops.h" /* 包含自身声明，让编译器核对函数签名是否一致 */

int add_int(int a, int b) {
    return a + b;
}

int mul_int(int a, int b) {
    return a * b;
}
