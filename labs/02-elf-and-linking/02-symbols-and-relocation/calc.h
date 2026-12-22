#ifndef SYSLAB_CALC_H
#define SYSLAB_CALC_H

/* 跨文件共享的全局变量声明（定义位于 calc.c） */
extern int global_factor;

/* 核心计算接口（定义位于 calc.c） */
int compute(int x);

/* 默认板卡名接口：在 calc.c 中以 weak 弱符号定义，可被强符号覆盖 */
const char *board_name(void);

#endif /* SYSLAB_CALC_H */
