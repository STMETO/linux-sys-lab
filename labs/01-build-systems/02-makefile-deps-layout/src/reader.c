#include "packet.h"
#include <stdio.h> /* printf */

void dump_packet(const struct Packet *pkt) {
    /* 同时打印结构体总大小和各字段值，便于肉眼发现 ABI 错位 */
    printf("[reader] sizeof(Packet)=%zu | id=%d, payload=%d\n",
           sizeof(*pkt), pkt->id, pkt->payload);
}
