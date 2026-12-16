#include <stdio.h> /* printf */

/*
 * 传感器读数统计程序（用于远程 GDB 调试练习）：
 *   - 原始采样数组中，负数（例如 -1）表示采样失败，需要过滤掉；
 *   - 大于等于 0 的值（包括 0 度）均为有效读数；
 *   - 以 {80, -1, 100, 0, -1, 60} 为例，有效读数为 {80, 100, 0, 60}，平均值应为 60。
 */

/*
 * 将原始数组 raw（共 n 个元素）中的有效读数复制到输出数组 out，
 * 返回筛选出的有效元素个数。
 */
static int filter_valid(const int *raw, int n, int *out) {
    int count = 0;
    for (int i = 0; i < n; i++) {
        if (raw[i] > 0) {
            out[count++] = raw[i];
        }
    }
    return count;
}

/*
 * 计算有效传感器读数的整数平均值：
 *   1. 先调用 filter_valid() 提取有效读数到局部数组 valid；
 *   2. 累加有效读数求总和 sum；
 *   3. 返回平均值。
 */
static int calc_average(const int *raw, int raw_n) {
    int valid[32]; /* 临时存放筛选后的有效读数 */
    int valid_n = filter_valid(raw, raw_n, valid);

    int sum = 0;
    for (int i = 0; i < valid_n; i++) {
        sum += valid[i];
    }

    return sum / raw_n;
}

int main(void) {
    /* 模拟一组传感器原始读数，其中 -1 代表异常采样 */
    int readings[] = {80, -1, 100, 0, -1, 60};
    /* 通过“数组总字节数 / 单个元素字节数”自动计算数组元素个数 */
    int n = (int)(sizeof(readings) / sizeof(readings[0]));

    int avg = calc_average(readings, n);
    printf("Input count    : %d\n", n);
    printf("Expected avg   : 60 (valid values: 80, 100, 0, 60)\n");
    printf("Calculated avg : %d\n", avg);

    /* 校验计算结果是否与预期一致，不一致时返回非 0 退出码 */
    if (avg != 60) {
        printf("RESULT: MISMATCH!\n");
        return 1;
    }

    printf("RESULT: PASS!\n");
    return 0;
}
