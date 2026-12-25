#include "math_ops.h"
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char *argv[])
{
    /* 默认处理 4 组采样；也支持通过命令行参数指定组数（用于演示 GDB 中 run <args>） */
    int count = 4;
    if (argc >= 2) {
        int arg_val = atoi(argv[1]);
        if (arg_val > 0 && arg_val <= 10) {
            count = arg_val;
        }
    }

    int total_energy = 0;

    for (int i = 1; i <= count; i++) {
        int raw = i * 2;
        int filtered = filter_sample(raw, 6);
        int sq = square_val(filtered);
        total_energy += sq;

        printf("step %d: raw=%d, filtered=%d, sq=%d, total=%d\n",
               i, raw, filtered, sq, total_energy);
    }

    printf("final total_energy (count=%d) = %d\n", count, total_energy);
    return 0;
}
