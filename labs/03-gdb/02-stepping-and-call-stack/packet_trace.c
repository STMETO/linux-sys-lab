#include <stdio.h>

/* 1. 累加一批采样值（忽略负数噪声）
 *    内含 8 次循环：专门用于练习 until 一键跳出循环，告别反复狂按 next */
static int sum_batch(const int *samples, int len)
{
    int sum = 0;
    int skipped = 0;

    for (int i = 0; i < len; i++) {
        if (samples[i] < 0) {
            skipped++;
            continue;
        }
        sum += samples[i];
    }

    return sum;
}

/* 2. 最内层函数：乘以增益并在超过阈值 200 时限幅
 *    位于 4 层调用链最深处（帧 #0），用于演练 finish 查看返回值，以及 bt/frame 向上追查调用链 */
static int apply_gain(int base, int gain)
{
    int scaled = base * gain;
    int limit = 200;

    if (scaled > limit) {
        return limit;
    }
    return scaled;
}

/* 3. 中间层函数：计算加权结果（帧 #1） */
static int compute_weighted_sum(int base, int gain)
{
    int bonus = 10;
    int gained = apply_gain(base, gain);
    return gained + bonus;
}

/* 4. 业务入口函数：处理单个传感器数据包（帧 #2） */
static int process_packet(int packet_id, const int *samples, int len, int gain)
{
    int base = sum_batch(samples, len);
    int result = compute_weighted_sum(base, gain);

    printf("packet #%d: base=%d, gain=%d -> result=%d\n",
           packet_id, base, gain, result);
    return result;
}

int main(void)
{
    int pkt1[8] = {10, 12, -5, 8, 15, 9, -2, 11};
    int pkt2[8] = {20, 18, 15, -3, 22, 16, 14, 19};

    int r1 = process_packet(101, pkt1, 8, 2);
    int r2 = process_packet(102, pkt2, 8, 2);

    printf("summary: pkt1=%d, pkt2=%d\n", r1, r2);
    return 0;
}
