#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    int device_id;
    int baud_rate;
    int enable_crc;   /* 缺陷埋点：快速配置分支漏掉了给该字段赋初值！ */
} SerialConfig;

typedef struct LeakNode {
    char *child_buf;
} LeakNode;

/* 用于演示 Memcheck 四类泄漏中的 still reachable 与 possibly lost */
static char *g_reachable_cache = NULL;
static char *g_interior_ptr    = NULL;

/* 填充串口配置：当 profile == 1 时，只填了前两个字段，漏掉了 enable_crc */
__attribute__((noinline))
static void fill_serial_config(SerialConfig *cfg, int profile)
{
    cfg->device_id = 42;
    cfg->baud_rate = 115200;
    if (profile == 0) {
        cfg->enable_crc = 1;
    }
}

/* 场景 1 (uninit)：未初始化读取控制分支（ASan 完全沉默漏检，Valgrind 一击必杀） */
__attribute__((noinline))
static void demo_uninit_read(void)
{
    SerialConfig local_cfg;   /* 第 34 行：栈上分配但未清零 */
    fill_serial_config(&local_cfg, 1);

    /* 单纯拷贝含未初始化字节的结构体，Memcheck 只传递 V-bits，不会误报警 */
    SerialConfig backup_cfg = local_cfg;

    /* 第 41 行：真正用未初始化的 enable_crc 决定 if 条件跳转时才触发报警！ */
    if (backup_cfg.enable_crc != 0) {
        printf("[uninit] CRC enabled (device=%d, baud=%d)\n",
               backup_cfg.device_id, backup_cfg.baud_rate);
    } else {
        printf("[uninit] CRC disabled (device=%d, baud=%d)\n",
               backup_cfg.device_id, backup_cfg.baud_rate);
    }
}

/* 场景 2 (invalid)：免重编在普通二进制上抓获堆越界写（Invalid write）与释放后读（Invalid read） */
__attribute__((noinline))
static void demo_invalid_heap(int idx)
{
    char *buf = (char *)malloc(8);
    if (!buf) return;
    memset(buf, 'A', 8);

    buf[idx] = 'Z';   /* 第 58 行：当 idx=8 时越界写 1 字节 -> Invalid write of size 1 */
    free(buf);        /* 第 59 行：释放堆块 */

    /* 第 62 行：释放后继续读取 -> Invalid read of size 1 */
    printf("[invalid] after free buf[0] = %c\n", buf[0]);
}

__attribute__((noinline))
static void strip_header_unsafe(char *dst, const char *src)
{
    /* 第 68 行：源与目的区间重叠时调用 strcpy 属于未定义行为（应改用 memmove） */
    strcpy(dst, src);
}

/* 场景 3 (overlap)：原地剥离 5 字节包头导致参数内存区间重叠 */
__attribute__((noinline))
static void demo_param_overlap(void)
{
    char frame[24] = "HEAD:1234567890";
    strip_header_unsafe(frame, frame + 5);
    printf("[overlap] stripped frame = %s\n", frame);
}

/* 场景 4 (leaks)：一次集齐 Valgrind 经典的四类内存泄漏定性 */
__attribute__((noinline))
static void demo_four_leaks(void)
{
    /* ① still reachable（128 字节）：退出时全局变量仍指着块首地址 */
    g_reachable_cache = (char *)malloc(128);
    if (g_reachable_cache) {
        strcpy(g_reachable_cache, "global-singleton-cache");
    }

    /* ② possibly lost（48 字节）：全局指针指在块中间（+8 内部指针），未指着首地址 */
    char *raw_block = (char *)malloc(48);
    if (raw_block) {
        strcpy(raw_block + 8, "payload-after-8B-header");
        g_interior_ptr = raw_block + 8;
    }

    /* ③ definitely lost（8 字节父节点） + ④ indirectly lost（64 字节子缓冲区） */
    LeakNode *parent = (LeakNode *)malloc(sizeof(LeakNode));
    if (parent) {
        parent->child_buf = (char *)malloc(64);
        if (parent->child_buf) {
            strcpy(parent->child_buf, "orphaned-child-data");
        }
        printf("[leaks] created node with child='%s'\n", parent->child_buf);
    }
}

int main(int argc, char *argv[])
{
    const char *mode = (argc >= 2) ? argv[1] : "uninit";

    if (strcmp(mode, "uninit") == 0) {
        demo_uninit_read();
    } else if (strcmp(mode, "invalid") == 0) {
        demo_invalid_heap(8);
    } else if (strcmp(mode, "overlap") == 0) {
        demo_param_overlap();
    } else if (strcmp(mode, "leaks") == 0) {
        demo_four_leaks();
    } else {
        fprintf(stderr, "Usage: %s [uninit|invalid|overlap|leaks]\n", argv[0]);
        return 1;
    }
    return 0;
}
