#include "packet.h"
#include <stdio.h> /* printf */

void dump_packet(const struct Packet *pkt) {
    /* 打印当前编译单元视角下的 sizeof(struct Packet) 及读取到的字段值 */
    printf("[reader] sizeof(Packet)=%zu | id=%d, payload=%d\n",
           sizeof(*pkt), pkt->id, pkt->payload);
}
