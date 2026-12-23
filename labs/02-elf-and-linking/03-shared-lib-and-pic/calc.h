#ifndef SYSLAB_SO_CALC_H
#define SYSLAB_SO_CALC_H

/* 位于动态库 libcalc.so 内部的默认可见全局变量（用于观察 -fPIC 经由 GOT 间接寻址） */
extern int g_scale;

/* 动态库导出函数：计算 base * g_scale + delta + s_bias
 * 同时读取：
 *   - 内部静态变量 s_bias（即使加 -fPIC 也直接 RIP 相对寻址，不经过 GOT）
 *   - 全局导出变量 g_scale（因可被符号抢占，加 -fPIC 时必须经由 GOT 间接访问） */
int scale_add(int base, int delta);

#endif /* SYSLAB_SO_CALC_H */
