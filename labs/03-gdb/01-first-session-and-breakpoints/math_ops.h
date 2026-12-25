#ifndef SYSLAB_GDB01_MATH_OPS_H
#define SYSLAB_GDB01_MATH_OPS_H

/* 对原始采样值做简单限幅滤波（超过上限则截断） */
int filter_sample(int raw, int max_limit);

/* 计算采样值的平方（用于累计能量） */
int square_val(int x);

#endif /* SYSLAB_GDB01_MATH_OPS_H */
