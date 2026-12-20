#include "sysinfo_util.h"

const char *sysinfo_target_arch(void) {
#if defined(__aarch64__)
    return "aarch64 (ARM64)";
#elif defined(__x86_64__)
    return "x86_64";
#elif defined(__arm__)
    return "arm (32-bit)";
#else
    return "unknown";
#endif
}

unsigned int sysinfo_pointer_bits(void) {
    return (unsigned int)(sizeof(void *) * 8u);
}

uint32_t sysinfo_checksum(const char *data, size_t len) {
    uint32_t h = 0;
    for (size_t i = 0; i < len; ++i) {
        h = h * 31u + (unsigned char)data[i];
    }
    return h;
}
