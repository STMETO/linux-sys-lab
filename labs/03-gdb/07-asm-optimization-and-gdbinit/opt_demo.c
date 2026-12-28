#include <stdio.h>

/* 轻量辅助函数：-O0 下会真正发起 call 调用；-O2 下会被编译器直接内联展开 */
static int scale_unit(int v, int gain)
{
    int doubled = v * gain;
    return doubled + 1;
}

/* 故意禁止内联：方便在 -O2 下依然能清晰观察函数调用时的寄存器传参（$rdi/$rsi/$rdx/$rcx） */
__attribute__((noinline))
static int finalize_score(int total, int bias)
{
    int adjusted = total + bias;
    return adjusted;
}

/* 核心统计函数：接收 4 个参数，正好对应 x86-64 的 4 个传参寄存器 RDI, RSI, RDX, RCX */
__attribute__((noinline))
int process_batch(const int *arr, int len, int gain, int bias)
{
    int sum = 0;
    int last_scaled = 0;
    int bonus_tag = gain * 10 + bias;   /* 中间变量：-O2 下容易被折叠或优化掉 */

    for (int i = 0; i < len; i++) {
        int raw = arr[i];
        int scaled = scale_unit(raw, gain);
        last_scaled = scaled;
        sum += scaled;
    }

    int final_val = finalize_score(sum, bonus_tag);
    printf("[batch] len=%d last_scaled=%d final=%d\n", len, last_scaled, final_val);
    return final_val;
}

int main(void)
{
    int data[5] = {10, 20, 30, 40, 50};
    int ans = process_batch(data, 5, 2, 5);
    printf("[main] ans=%d\n", ans);
    return 0;
}
