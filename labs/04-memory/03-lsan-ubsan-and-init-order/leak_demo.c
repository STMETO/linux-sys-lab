#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct PacketNode {
    char *payload;             /* 子堆块：一旦父节点丢失，它将变成 Indirect leak（间接泄漏） */
    struct PacketNode *next;
} PacketNode;

/* 全局缓存指针：程序退出时仍有全局变量指着它（可达 Reachable），因此 LSan 不会判为泄漏 */
static char *g_global_cache = NULL;

/* 模拟无法修改源码的第三方 SDK 初始化：内部申请 64 字节后丢失指针，演示用 lsan.supp 屏蔽噪音 */
__attribute__((noinline))
void legacy_sdk_init(void)
{
    volatile char *sdk_buf = (char *)malloc(64);
    if (sdk_buf) {
        sdk_buf[0] = 'V';
        sdk_buf[1] = '\0';
    }
}

/* 辅助创建单节点数据包（分离构造函数，避免节点地址残留在调用者寄存器中） */
__attribute__((noinline))
static PacketNode *create_packet(const char *msg)
{
    PacketNode *node = (PacketNode *)malloc(sizeof(PacketNode));
    if (!node) return NULL;

    node->payload = (char *)malloc(128);
    node->next = NULL;
    if (node->payload) {
        strcpy(node->payload, msg);
    }
    return node;
}

__attribute__((noinline))
void process_one_request(void)
{
    PacketNode *pkt = create_packet("sensor-frame-data");
    if (!pkt) return;

    printf("[leak] handled packet: %s\n", pkt->payload);
    /* 缺陷：用完忘了释放 pkt->payload 和 pkt！
     *       pkt（16 字节）失去所有引用 -> Direct leak（直接泄漏）
     *       pkt->payload（128 字节）仅被已泄漏的 pkt 指着 -> Indirect leak（间接泄漏） */
}

int main(void)
{
    g_global_cache = (char *)malloc(256);
    if (g_global_cache) {
        strcpy(g_global_cache, "still-reachable-cache");
    }

    legacy_sdk_init();
    process_one_request();

    printf("[leak] program finishing normally...\n");
    return 0;
}
