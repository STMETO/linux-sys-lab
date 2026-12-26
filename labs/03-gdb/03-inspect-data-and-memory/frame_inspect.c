#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* 模拟嵌入式设备上报的一帧传感器数据
 * 注意字段顺序故意包含 1/4/2/2/8/8 字节类型，方便用 ptype /o 和 x/ 观察内存对齐与小端序 */
typedef struct {
    uint8_t tag;          /* 1 字节：帧类型标记（'A' 的 ASCII 码为 0x41） */
    uint32_t magic;       /* 4 字节：协议魔数 0x12345678（观察小端字节序） */
    uint16_t flags;       /* 2 字节：状态位掩码（bit0=在线, bit2=已校准 -> 0x0005） */
    uint16_t sample_cnt;  /* 2 字节：采样数组长度 */
    const char *name;     /* 8 字节：设备名字符串指针 */
    int *samples;         /* 8 字节：指向堆上动态数组的指针（函数里只看得到指针） */
} DeviceFrame;

/* 计算有效帧的采样均值：可用于正常流程，也演示在 GDB 中用 call 临时调用函数 */
int calc_sample_avg(const DeviceFrame *f)
{
    int sum = 0;
    for (int i = 0; i < f->sample_cnt; i++) {
        sum += f->samples[i];
    }
    return (f->sample_cnt > 0) ? (sum / f->sample_cnt) : 0;
}

/* 校验协议魔数与全部采样点（合法范围 0 ~ 100）
 * 正常返回 0；发现异常采样返回 -1 */
int validate_frame(const DeviceFrame *f)
{
    if (f->magic != 0x12345678U) {
        printf("[check] FAIL: bad magic=0x%08x\n", f->magic);
        return -1;
    }

    for (int i = 0; i < f->sample_cnt; i++) {
        int val = f->samples[i];
        if (val < 0 || val > 100) {
            printf("[check] FAIL: sample[%d] = %d (out of range 0..100)\n", i, val);
            return -1;
        }
    }

    return 0;
}

int main(void)
{
    /* 在堆上申请 6 个采样点，其中索引 4 故意混入异常读数 -999 */
    int *raw_samples = (int *)malloc(6 * sizeof(int));
    if (!raw_samples) {
        perror("malloc");
        return 1;
    }
    int init_data[6] = {21, 24, 23, 25, -999, 26};
    memcpy(raw_samples, init_data, sizeof(init_data));

    /* 先清零整个结构体（确保对齐填充字节全为 0x00，便于用 x/16xb 清楚识别） */
    DeviceFrame frame;
    memset(&frame, 0, sizeof(frame));
    frame.tag        = 'A';
    frame.magic      = 0x12345678U;
    frame.flags      = 0x0005;   /* 二进制 0000 0101：bit0 与 bit2 置位 */
    frame.sample_cnt = 6;
    frame.name       = "temp-sensor-01";
    frame.samples    = raw_samples;

    printf("[frame] name=%s tag='%c' magic=0x%08x flags=0x%04x cnt=%u\n",
           frame.name, frame.tag, frame.magic, frame.flags, frame.sample_cnt);

    if (validate_frame(&frame) == 0) {
        int avg = calc_sample_avg(&frame);
        printf("[result] frame OK, avg=%d\n", avg);
    } else {
        printf("[result] frame rejected (err=-1)\n");
    }

    free(raw_samples);
    return 0;
}
