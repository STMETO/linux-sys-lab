#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* 全局校准系数表：共 4 个 int（占 16 字节，合法下标 0 ~ 3） */
static int g_calib_table[4] = {100, 105, 110, 115};

/* 场景 1：堆缓冲区越界写（Heap-buffer-overflow）
 * 模拟字符串/设备序列号处理中极常见的 off-by-one（<= 写多了 1 个字节） */
__attribute__((noinline))
static void demo_heap_overflow(int write_len)
{
    /* 申请 10 字节堆内存（合法下标 0 ~ 9；特意选非 8 倍数大小 10，便于观察影子字节 02） */
    char *sn = (char *)malloc(10);
    if (!sn) {
        return;
    }

    /* 缺陷：当 write_len == 10 时，i <= write_len 会多写第 11 个字节 sn[10] */
    for (int i = 0; i <= write_len; i++) {
        sn[i] = (i == write_len) ? '\0' : ('A' + i);
    }

    printf("[heap] serial=%s (exit without crash!)\n", sn);
    free(sn);
}

/* 场景 2：栈缓冲区越界写（Stack-buffer-overflow）
 * 局部数组只有 4 个元素，运行时下标 idx=4 越界写入紧邻的栈空间 */
__attribute__((noinline))
static void demo_stack_overflow(int idx, int val)
{
    int scores[4] = {10, 20, 30, 40};
    int guard_note = 7;

    /* 缺陷：idx == 4 时越过 scores[0..3] 的右边界 */
    scores[idx] = val;

    printf("[stack] scores[0]=%d, guard_note=%d (exit without crash!)\n",
           scores[0], guard_note);
}

/* 场景 3：全局数组越界读（Global-buffer-overflow）
 * 不仅越界“写”会被抓，哪怕只是越界“读”一次，ASan 同样立刻拦截 */
__attribute__((noinline))
static void demo_global_overflow(int idx)
{
    /* 缺陷：idx == 4 时读取了 g_calib_table 右侧红区 */
    int factor = g_calib_table[idx];
    printf("[global] g_calib_table[%d] = %d (exit without crash!)\n", idx, factor);
}

int main(int argc, char *argv[])
{
    const char *mode = (argc >= 2) ? argv[1] : "heap";

    if (strcmp(mode, "heap") == 0) {
        demo_heap_overflow(10);     /* 10 字节缓冲区却写到了下标 10（第 11 字节） */
    } else if (strcmp(mode, "stack") == 0) {
        demo_stack_overflow(4, 999); /* 4 元素局部数组写到了下标 4 */
    } else if (strcmp(mode, "global") == 0) {
        demo_global_overflow(4);    /* 4 元素全局数组读到了下标 4 */
    } else {
        fprintf(stderr, "Usage: %s [heap|stack|global]\n", argv[0]);
        return 1;
    }

    return 0;
}
