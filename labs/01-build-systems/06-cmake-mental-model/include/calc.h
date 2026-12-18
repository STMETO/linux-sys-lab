#ifndef CALC_H
#define CALC_H

/* 头文件保护宏：防止同一头文件被重复包含 */

/* 计算两整数之和 */
int add_int(int a, int b);

/* 计算两整数之积 */
int mul_int(int a, int b);

/* 按统一格式打印一条二元运算结果 */
void print_result(const char *op, int a, int b, int result);

#endif /* CALC_H */
