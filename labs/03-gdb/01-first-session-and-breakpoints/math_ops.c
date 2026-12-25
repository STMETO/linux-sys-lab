#include "math_ops.h"

/* 限幅滤波：如果采样值超过 max_limit，则截断为 max_limit */
int filter_sample(int raw, int max_limit)
{
    if (raw < 0) {
        return 0;
    }
    if (raw > max_limit) {
        return max_limit;
    }
    return raw;
}

/* 计算平方值（演示跨文件设置断点：break math_ops.c:18） */
int square_val(int x)
{
    int result = x * x;
    return result;
}
