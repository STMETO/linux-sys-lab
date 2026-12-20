#include "sysinfo_util.h"
#include <stdio.h>
#include <string.h>

int main(void) {
    const char *sample = "sensor-ok";
    uint32_t crc = sysinfo_checksum(sample, strlen(sample));

    printf("Target Arch : %s (%u-bit)\n",
           sysinfo_target_arch(),
           sysinfo_pointer_bits());
    printf("Build Type  : %s\n", SYSLAB_BUILD_TYPE);
    printf("Sample Text : %s\n", sample);
    printf("Checksum    : 0x%08x\n", crc);
    return 0;
}
