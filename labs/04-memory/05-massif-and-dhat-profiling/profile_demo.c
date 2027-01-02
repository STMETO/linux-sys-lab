#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ============================================================
 * 场景 1 (spike)：零内存泄漏，但批处理攒包导致堆峰值冲上 ~12.5 MB
 * ============================================================ */
#define STEADY_CACHE_BYTES (512 * 1024)       /* 512 KB 常驻设备映射表 */
#define BURST_COUNT        64                 /* 一次攒齐 64 帧才批量处理 */
#define FRAME_BYTES        (128 * 1024)       /* 每帧 128 KB -> 合计 8 MB */
#define WORKSPACE_BYTES    (4 * 1024 * 1024)  /* 临时解压工作区 4 MB */

__attribute__((noinline))
static char *load_steady_cache(void)
{
    char *cache = (char *)malloc(STEADY_CACHE_BYTES);
    if (cache) {
        memset(cache, 0x11, STEADY_CACHE_BYTES);
    }
    return cache;
}

__attribute__((noinline))
static char *build_temp_workspace(void)
{
    /* 额外申请 4 MB 临时工作区，把瞬时堆水位推向最高峰 */
    char *ws = (char *)malloc(WORKSPACE_BYTES);
    if (ws) {
        memset(ws, 0x22, WORKSPACE_BYTES);
    }
    return ws;
}

__attribute__((noinline))
static void process_burst_frames(void)
{
    char *frames[BURST_COUNT] = {0};

    /* 缺陷设计：没有流式逐帧处理，而是先把 64 帧（8 MB）全部攒在内存里 */
    for (int i = 0; i < BURST_COUNT; i++) {
        frames[i] = (char *)malloc(FRAME_BYTES);
        if (frames[i]) {
            frames[i][0] = (char)i;
            frames[i][FRAME_BYTES - 1] = (char)i;
        }
    }

    /* 峰值时刻：8 MB 帧数组 + 4 MB 临时工作区 + 512 KB 常驻表同时在线！ */
    char *ws = build_temp_workspace();
    if (ws) {
        printf("[spike] peak reached: 64 frames (8 MiB) + workspace (4 MiB) + cache (512 KiB)\n");
        free(ws);
    }

    /* 退出前把所有帧全部释放干净 -> Memcheck / LSan 报告 0 泄漏！ */
    for (int i = 0; i < BURST_COUNT; i++) {
        free(frames[i]);
    }
}

static void run_heap_spike(void)
{
    char *cache = load_steady_cache();
    process_burst_frames();
    free(cache);
}

/* ============================================================
 * 场景 2 (stack)：堆分配极少，但深层递归每层在栈上开 32 KB 大数组
 * ============================================================ */
__attribute__((noinline))
static int parse_nested_tlv(int depth)
{
    /* 每层栈帧开辟 32 KB 局部缓冲区，递归 16 层累计消耗超过 512 KB 栈空间 */
    volatile char scratch[32 * 1024];
    scratch[0] = (char)depth;
    scratch[sizeof(scratch) - 1] = (char)(depth + 1);

    if (depth <= 1) {
        return (int)scratch[0];
    }
    return (int)scratch[0] + parse_nested_tlv(depth - 1);
}

static void run_stack_peak(void)
{
    int sum = parse_nested_tlv(16);
    printf("[stack] nested TLV recursion finished (checksum=%d)\n", sum);
}

/* ============================================================
 * 场景 3 (waste)：DHAT 访问效率诊断（大块极低利用率 + 高频短命小块抖动）
 * ============================================================ */
typedef struct {
    uint32_t seq;
    uint32_t payload_len;
    char     reserved_payload[4088]; /* 整块 4096 B，但 99.8% 的空间从未读写过！ */
} BloatedPacket;

__attribute__((noinline))
static uint64_t alloc_bloated_packets(void)
{
    BloatedPacket *slots[100] = {0};
    uint64_t total_len = 0;

    /* 申请 100 个 4 KB 报文槽（共 409,600 B），但每个只写 8 字节头、只读 4 字节！ */
    for (int i = 0; i < 100; i++) {
        slots[i] = (BloatedPacket *)malloc(sizeof(BloatedPacket));
        if (slots[i]) {
            slots[i]->seq = (uint32_t)i;
            slots[i]->payload_len = 64;
            total_len += slots[i]->payload_len;
        }
    }

    for (int i = 0; i < 100; i++) {
        free(slots[i]);
    }
    return total_len;
}

__attribute__((noinline))
static size_t churn_tiny_tokens(void)
{
    size_t acc = 0;

    /* 循环 5000 次频繁 malloc(32) + free：峰值仅 32 B（Massif 几乎看不见），但累计抖动 5000 次！ */
    for (int i = 0; i < 5000; i++) {
        char *tok = (char *)malloc(32);
        if (tok) {
            memcpy(tok, "TOKEN_OK", 9);
            acc += (unsigned char)tok[0];
            free(tok);
        }
    }
    return acc;
}

static void run_dhat_waste(void)
{
    uint64_t len_sum = alloc_bloated_packets();
    size_t tok_sum = churn_tiny_tokens();
    printf("[waste] bloated_len_sum=%llu, churn_tok_sum=%zu\n",
           (unsigned long long)len_sum, tok_sum);
}

int main(int argc, char *argv[])
{
    const char *mode = (argc >= 2) ? argv[1] : "spike";

    if (strcmp(mode, "spike") == 0) {
        run_heap_spike();
    } else if (strcmp(mode, "stack") == 0) {
        run_stack_peak();
    } else if (strcmp(mode, "waste") == 0) {
        run_dhat_waste();
    } else {
        fprintf(stderr, "Usage: %s [spike|stack|waste]\n", argv[0]);
        return 1;
    }
    return 0;
}
