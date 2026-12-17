#include "logger.h" /* log_stage */
#include "packet.h" /* struct Packet、fill_packet、dump_packet */
#include <stdio.h>  /* printf */

int main(void) {
    struct Packet pkt;

    log_stage("initializing packet");
    fill_packet(&pkt, 1001, 4242);

    printf("[main]   sizeof(Packet)=%zu | expected: id=1001, payload=4242\n",
           sizeof(pkt));
    dump_packet(&pkt);
    return 0;
}
