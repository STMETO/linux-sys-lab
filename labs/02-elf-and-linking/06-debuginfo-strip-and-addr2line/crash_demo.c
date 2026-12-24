#define _GNU_SOURCE
#include <dlfcn.h>
#include <execinfo.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <ucontext.h>
#include <unistd.h>

/* 模拟生产环境的崩溃日志采集器（捕获 SIGSEGV，打印指令地址、PIE 基址与调用栈）
 * 说明：为演示清晰这里使用了 printf / backtrace_symbols，真实生产信号处理函数
 * 应尽量只用异步信号安全（async-signal-safe）的系统调用 write() 或交由 core dump 处理 */
static void segv_handler(int sig, siginfo_t *si, void *ucontext_ptr)
{
    ucontext_t *uc = (ucontext_t *)ucontext_ptr;
    uintptr_t pc = 0;

#if defined(__x86_64__)
    pc = (uintptr_t)uc->uc_mcontext.gregs[REG_RIP];
#elif defined(__aarch64__)
    pc = (uintptr_t)uc->uc_mcontext.pc;
#endif

    /* 通过 dladdr 查询包含该指令地址的 ELF 模块加载基址（PIE 换算关键） */
    Dl_info info;
    uintptr_t base = 0;
    const char *obj_name = "<unknown>";
    if (dladdr((void *)pc, &info) != 0 && info.dli_fbase != NULL) {
        base = (uintptr_t)info.dli_fbase;
        if (info.dli_fname != NULL) {
            obj_name = info.dli_fname;
        }
    }

    fprintf(stderr, "\n=== CRASH REPORT (signal %d: SIGSEGV) ===\n", sig);
    fprintf(stderr, "faulting memory addr : %p\n", si->si_addr);
    fprintf(stderr, "module               : %s\n", obj_name);
    fprintf(stderr, "runtime RIP (PC)     : 0x%lx\n", (unsigned long)pc);
    fprintf(stderr, "PIE load base        : 0x%lx\n", (unsigned long)base);
    fprintf(stderr, "ELF virtual addr     : 0x%lx  (RIP - load_base)\n",
            (unsigned long)(pc - base));

    /* 打印原始调用栈（strip 后不再含函数名，仅剩 (+0x偏移) [运行时地址]） */
    void *frames[16];
    int n = backtrace(frames, 16);
    char **syms = backtrace_symbols(frames, n);
    fprintf(stderr, "\n--- raw backtrace (%d frames) ---\n", n);
    for (int i = 0; i < n; i++) {
        fprintf(stderr, "  #%d %s\n", i, syms ? syms[i] : "<unavailable>");
    }
    free(syms);

    _exit(128 + sig);
}

/* 构造清晰的三层业务调用链：main -> handle_packet -> parse_sensor_frame -> write_reading */
__attribute__((noinline))
static void write_reading(int *out_slot, int scaled_value)
{
    /* 故障现场：当 out_slot 为 NULL 时，在此行触发空指针写入崩溃（SIGSEGV） */
    *out_slot = scaled_value;
}

__attribute__((noinline))
static void parse_sensor_frame(int raw_value, int *out_slot)
{
    int scaled = raw_value * 10 + 5;
    write_reading(out_slot, scaled);
}

__attribute__((noinline))
static void handle_packet(int packet_id, int trigger_bug)
{
    int normal_slot = 0;
    int *target = trigger_bug ? NULL : &normal_slot;
    parse_sensor_frame(packet_id, target);
    printf("[ok] packet #%d stored value = %d\n", packet_id, normal_slot);
}

int main(int argc, char *argv[])
{
    /* 注册 SIGSEGV 处理器以模拟嵌入式设备现场落盘崩溃日志 */
    struct sigaction sa;
    sa.sa_sigaction = segv_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &sa, NULL);

    /* 默认安全运行；传入 --crash 参数时触发第 2 个包的空指针崩溃 */
    int do_crash = (argc >= 2 && argv[1][0] == '-' && argv[1][1] == '-');

    handle_packet(1, 0);
    if (do_crash) {
        printf("[run] feeding malformed packet #2 (triggering NULL write)...\n");
        handle_packet(2, 1);
    }
    return 0;
}
