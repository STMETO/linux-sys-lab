#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* 记录收到 SIGUSR1 热重载信号的次数（使用 volatile sig_atomic_t 保证信号处理安全） */
static volatile sig_atomic_t g_reload_cnt = 0;

/* 记录已成功处理的传感器数据包数量（用于 gcore 活体快照观察运行态内存） */
static int g_processed_pkts = 0;

/* SIGUSR1 信号处理函数：正常业务逻辑，收到后递增计数并打印提示，不该导致程序崩溃 */
static void on_sigusr1(int signo)
{
    (void)signo;
    g_reload_cnt++;
    /* 信号处理函数里使用异步信号安全的 write()，避免调用非安全的 printf() */
    const char msg[] = "[signal] caught SIGUSR1 -> reload config\n";
    ssize_t ignored = write(STDOUT_FILENO, msg, sizeof(msg) - 1);
    (void)ignored;
}

/* 最内层写入函数（帧 #0）：若调用方传入 NULL 指针，解引用写入将直接触发 SIGSEGV */
static void write_metric(int *out_slot, int value)
{
    *out_slot = value;   /* 崩溃现场：当 out_slot == NULL 时触发段错误 */
}

/* 中间层解析函数（帧 #1）：对原始值放大两倍后写入目标槽位 */
static void parse_sensor(int sensor_id, int raw, int *out_slot)
{
    int scaled = raw * 2;
    printf("[parse] sensor=%d raw=%d scaled=%d\n", sensor_id, raw, scaled);
    write_metric(out_slot, scaled);
}

/* 外层分发函数（帧 #2）：组装数据并调用解析流程 */
static void dispatch_packet(int packet_id, int raw, int *out_slot)
{
    parse_sensor(packet_id, raw, out_slot);
    g_processed_pkts++;
}

int main(int argc, char *argv[])
{
    const char *mode = (argc >= 2) ? argv[1] : "crash";

    /* 注册 SIGUSR1 信号处理函数 */
    signal(SIGUSR1, on_sigusr1);

    if (strcmp(mode, "sig") == 0) {
        /* 模式 1：演示正常业务信号（连续触发两次 SIGUSR1） */
        printf("[sig] pid=%d, raising SIGUSR1 twice...\n", getpid());
        fflush(stdout);
        raise(SIGUSR1);
        raise(SIGUSR1);
        printf("[sig] done, g_reload_cnt=%d\n", (int)g_reload_cnt);
        return 0;
    }

    if (strcmp(mode, "alive") == 0) {
        /* 模式 2：模拟持续运行的服务（方便用 gcore 在不杀死进程的前提下抓活体快照） */
        int slot = 0;
        printf("[alive] pid=%d, running heartbeat loop (Ctrl+C to stop)...\n", getpid());
        fflush(stdout);
        for (int i = 1; i <= 30; i++) {
            dispatch_packet(200 + i, i * 10, &slot);
            fflush(stdout);
            sleep(1);
        }
        return 0;
    }

    /* 模式 3（默认 crash）：第 101、102 号包正常，第 103 号包因空指针缺陷触发 SIGSEGV */
    int result_slot = 0;
    dispatch_packet(101, 25, &result_slot);
    dispatch_packet(102, 48, &result_slot);
    dispatch_packet(103, 72, NULL);   /* 故意传入 NULL，模拟线上偶发空指针崩溃 */

    printf("[done] processed=%d last=%d\n", g_processed_pkts, result_slot);
    return 0;
}
