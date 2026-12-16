/* 启用 POSIX.1-2008 接口定义，确保 struct sigaction 与 sigaction() 可见 */
#define _POSIX_C_SOURCE 200809L

#include <signal.h>  /* sigaction、SIGUSR1、SIGTERM、SIGINT、sig_atomic_t */
#include <stdio.h>   /* printf、fopen、fprintf、fflush、perror */
#include <stdlib.h>  /* 标准库通用定义 */
#include <unistd.h>  /* getpid()、sleep() */

/*
 * 信号处理函数可能在程序执行的任意时刻被内核异步触发，
 * 因此跨主循环与信号处理函数共享的标志位需同时满足两点：
 *   - volatile     : 防止编译器把变量缓存到寄存器而忽略其在信号处理中的修改
 *   - sig_atomic_t : 保证单次读写是原子的，不会被信号打断成半截数据
 */
static volatile sig_atomic_t g_running = 1;     /* 1 表示继续循环，0 表示准备退出 */
static volatile sig_atomic_t g_dump_stats = 0;  /* 收到 SIGUSR1 时置 1，通知主循环输出统计 */

/* 处理 SIGTERM / SIGINT：只修改退出标志，不在信号处理函数里直接做复杂 I/O */
static void handle_sigterm(int sig) {
    (void)sig; /* 显式消除“未使用参数”的编译警告 */
    g_running = 0;
}

/* 处理 SIGUSR1（用户自定义信号）：仅设置标记，由主循环安全打印当前计数 */
static void handle_sigusr1(int sig) {
    (void)sig;
    g_dump_stats = 1;
}

int main(void) {
    /*
     * 使用 sigaction 注册信号处理函数（相比早期 signal()，行为在不同系统间更一致）。
     * 初始化为 {0} 可清空掩码和标志位，避免未初始化字段带来随机行为。
     */
    struct sigaction sa_term = {0};
    sa_term.sa_handler = handle_sigterm;
    sigaction(SIGTERM, &sa_term, NULL); /* kill -TERM <PID> 时触发 */
    sigaction(SIGINT, &sa_term, NULL);  /* 终端按下 Ctrl+C 时触发 */

    struct sigaction sa_usr1 = {0};
    sa_usr1.sa_handler = handle_sigusr1;
    sigaction(SIGUSR1, &sa_usr1, NULL); /* kill -USR1 <PID> 时触发 */

    /*
     * 打开日志文件（覆盖写入模式 "w"）。
     * 进程运行期间该文件描述符一直保持打开，在 /proc/<PID>/fd 下可以看到它对应的编号（通常为 3）。
     */
    FILE *logfp = fopen("/tmp/heartbeat.log", "w");
    if (!logfp) {
        perror("fopen /tmp/heartbeat.log");
        return 1;
    }

    int count = 0;
    printf("heartbeat started: pid=%d, log=/tmp/heartbeat.log\n", getpid());
    printf("Send SIGUSR1 to print stats, SIGTERM or Ctrl+C to stop.\n");
    fflush(stdout); /* 立即刷新标准输出缓冲，防止输出被重定向时滞留在缓冲区 */

    while (g_running) {
        count++;

        /* 写入日志文件并立刻 fflush，使另一个终端能实时看到最新记录 */
        fprintf(logfp, "beat=%d pid=%d\n", count, getpid());
        fflush(logfp);

        /* 在当前终端打印本次心跳 */
        printf("[beat #%03d] alive (pid=%d)\n", count, getpid());
        fflush(stdout);

        /* 如果刚才收到了 SIGUSR1，就在主循环里安全输出累计次数并清除标志 */
        if (g_dump_stats) {
            g_dump_stats = 0;
            printf(">>> [SIGUSR1 received] total beats so far: %d <<<\n", count);
            fflush(stdout);
        }

        /* 休眠 1 秒；若期间收到信号，sleep() 会被提前打断返回 */
        sleep(1);
    }

    printf("heartbeat exiting cleanly after %d beats.\n", count);
    fclose(logfp); /* 退出前关闭文件，确保缓冲数据完整写回磁盘 */
    return 0;
}
