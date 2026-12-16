#include "packet.h"
#include <string.h> /* memset */

void fill_packet(struct Packet *pkt, int id, int payload) {
    /* 先清空整块结构体内存，避免未初始化字段残留垃圾值 */
    memset(pkt, 0, sizeof(*pkt));
    pkt->id = id;
    pkt->payload = payload;
}
