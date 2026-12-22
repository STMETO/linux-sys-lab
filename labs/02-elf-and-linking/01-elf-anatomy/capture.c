#include <stdio.h>

/* 1 MiB 采样缓冲区：用于放大观察 .bss 与 .data 对 ELF 文件体积的影响 */
#define CAPACITY (1024 * 1024)

/* 只读全局数组 -> 编译器放入 .rodata 节 */
const char channel[] = "sensor-A";

/* 已初始化为非零值的全局变量 -> 编译器放入 .data 节 */
int period_ms = 20;

/*
 * 通过编译宏 MARK_FIRST 切换同一数组的初始化方式：
 *   - 定义 MARK_FIRST   : 首元素非零 -> 整个 1 MiB 数组进入 .data，真实写入磁盘
 *   - 未定义 MARK_FIRST : 默认全零   -> 进入 .bss（NOBITS），磁盘不存这 1 MiB 零字节
 */
#ifdef MARK_FIRST
unsigned char samples[CAPACITY] = {1};
#else
unsigned char samples[CAPACITY];
#endif

int main(void)
{
    const size_t last = sizeof(samples) - 1;

    printf("channel=%s period=%d ms capacity=%zu bytes\n",
           channel, period_ms, sizeof(samples));
    printf("addr: channel=%p period_ms=%p samples=%p\n",
           (void *)channel, (void *)&period_ms, (void *)samples);

    /* 验证即使 .bss 在文件里不占空间，运行时仍能正常读写首尾字节 */
    printf("before: first=%u last=%u\n", samples[0], samples[last]);
    samples[last] = 42;
    printf("after : first=%u last=%u\n", samples[0], samples[last]);
    return 0;
}
