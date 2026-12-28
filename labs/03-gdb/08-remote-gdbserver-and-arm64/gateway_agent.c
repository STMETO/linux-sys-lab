#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* 模拟边缘网关上报的遥测数据包 */
typedef struct {
    int sensor_id;     /* 传感器编号 */
    int raw_temp;      /* 原始温度读数 */
    int calibrated;    /* 校准后的输出值 */
} TelemetryPacket;

/* 全局运行参数：可通过远程 GDB 在线查看或用 set var 动态热调 */
static int g_gain = 2;
static int g_offset = -5;
static int g_sent_count = 0;

/* 核心校准函数：我们将从 Host 远程在剥离版靶机程序上按源码行拦截它 */
int process_telemetry(TelemetryPacket *pkt, int gain, int offset)
{
    int scaled = pkt->raw_temp * gain;
    pkt->calibrated = scaled + offset;
    g_sent_count++;
    return pkt->calibrated;
}

int main(int argc, char *argv[])
{
    int daemon_mode = (argc >= 2 && strcmp(argv[1], "daemon") == 0);

    if (daemon_mode) {
        /* 守护模式：模拟已在靶机后台长期运行的采集服务，供 gdbserver --attach 演练 */
        printf("[daemon] pid=%d started (gain=%d, offset=%d)\n",
               getpid(), g_gain, g_offset);
        fflush(stdout);

        for (int seq = 1; seq <= 30; seq++) {
            TelemetryPacket pkt = { .sensor_id = 100 + seq, .raw_temp = 25, .calibrated = 0 };
            int out = process_telemetry(&pkt, g_gain, g_offset);
            printf("[daemon] seq=%d id=%d raw=%d gain=%d -> calibrated=%d (total=%d)\n",
                   seq, pkt.sensor_id, pkt.raw_temp, g_gain, out, g_sent_count);
            fflush(stdout);
            sleep(1);
        }
        return 0;
    }

    /* 默认单次模式：连续处理 3 帧数据后退出，供 gdbserver 直接启动调试 */
    int inputs[3] = {20, 28, 36};
    for (int i = 0; i < 3; i++) {
        TelemetryPacket pkt = { .sensor_id = 1 + i, .raw_temp = inputs[i], .calibrated = 0 };
        int out = process_telemetry(&pkt, g_gain, g_offset);
        printf("[once] sensor=%d raw=%d -> calibrated=%d\n",
               pkt.sensor_id, pkt.raw_temp, out);
        fflush(stdout);
    }

    printf("[once] done, total sent=%d\n", g_sent_count);
    return 0;
}
