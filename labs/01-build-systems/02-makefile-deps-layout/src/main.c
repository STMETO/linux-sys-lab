#include "packet.h"
#include <stdio.h> /* printf */

int main(void) {
    struct Packet pkt;

    /* 写入 id=1001, payload=4242 */
    fill_packet(&pkt, 1001, 4242);

    printf("[main]   sizeof(Packet)=%zu | expected: id=1001, payload=4242\n",
           sizeof(pkt));
    dump_packet(&pkt);
    return 0;
}
