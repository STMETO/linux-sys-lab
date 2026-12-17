#include "packet.h"
#include <string.h> /* memset */

void fill_packet(struct Packet *pkt, int id, int payload) {
    /* 先将整块结构体清零，再按当前编译期看到的结构体偏移写入各字段 */
    memset(pkt, 0, sizeof(*pkt));
    pkt->id = id;
    pkt->payload = payload;
}
