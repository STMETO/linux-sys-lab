#include <stdio.h>

/* 全局监控上下文：alarm_limit 紧挨在 history[8] 后面（偏移 32 字节处）
 * 一旦对 history 写入下标 8，就会悄无声息地把 alarm_limit 踩坏 */
typedef struct {
    int history[8];    /* 偏移 0 ~ 31：环形保存最近 8 条读数 */
    int alarm_limit;   /* 偏移 32 ~ 35：告警阈值，初始化为 80，正常绝不该被改写 */
    int bad_count;     /* 偏移 36 ~ 39：统计超标次数 */
} SystemContext;

static SystemContext g_ctx;

/* 模拟传感器每轮巡检产生的读数：平时在 25 ~ 60 之间，第 73 ~ 75 轮出现温度尖峰 */
static int read_sensor(int tick)
{
    if (tick >= 73 && tick <= 75) {
        return 85 + (tick - 73) * 10;   /* 85, 95, 105 */
    }
    return 30 + (tick % 20);            /* 30 ~ 49 正常区间 */
}

/* 记录历史读数：当外部传入越界槽位 slot=8 时，会直接踩坏紧邻的 alarm_limit */
static void record_history(int slot, int val)
{
    g_ctx.history[slot] = val;
}

/* 辅助计算写入槽位：正常应在 0 ~ 7 之间，但在 tick == 64 时因逻辑失误返回了 8 */
static int calc_slot(int tick)
{
    if (tick == 64) {
        return 8;   /* 故意埋入的越界 bug：合法范围应为 0 ~ 7 */
    }
    return tick % 8;
}

/* 单轮巡检逻辑：采样 -> 写入历史 -> 与告警阈值比较 */
static void run_tick(int tick)
{
    int reading = read_sensor(tick);
    int slot = calc_slot(tick);

    /* 在第 64 轮故意传入一个异常标记值 9999，用来让越界踩踏现象一眼可见 */
    int store_val = (tick == 64) ? 9999 : reading;
    record_history(slot, store_val);

    if (reading > g_ctx.alarm_limit) {
        g_ctx.bad_count++;
    }
}

int main(void)
{
    /* 全文唯一一处显式给 alarm_limit 赋值的代码 */
    g_ctx.alarm_limit = 80;
    g_ctx.bad_count = 0;

    for (int tick = 0; tick < 100; tick++) {
        run_tick(tick);
    }

    printf("[summary] total ticks=100, bad_count=%d, alarm_limit=%d\n",
           g_ctx.bad_count, g_ctx.alarm_limit);

    if (g_ctx.alarm_limit != 80) {
        printf("[ERROR] alarm_limit was corrupted: expected 80, got %d!\n",
               g_ctx.alarm_limit);
    }

    return 0;
}
