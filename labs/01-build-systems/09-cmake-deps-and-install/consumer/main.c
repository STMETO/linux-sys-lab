#include <stdio.h>
#include <string.h>
#include "syslab/codec.h" /* 来自已安装包的 <prefix>/include/syslab/codec.h */

int main(void) {
    const char *msg = "Hello from independent consumer using installed SysLab package!";
    unsigned char compressed[256];
    size_t comp_len = sizeof(compressed);
    char restored[256];
    size_t rest_len = sizeof(restored);

    syslab_log("consumer-app", syslab_core_banner());

    uint32_t crc = syslab_crc32(msg, strlen(msg));
    if (syslab_compress_text(msg, compressed, &comp_len) != 0) {
        fprintf(stderr, "compress failed\n");
        return 1;
    }
    if (syslab_decompress_text(compressed, comp_len, restored, &rest_len) != 0) {
        fprintf(stderr, "decompress failed\n");
        return 1;
    }

    printf("Original size   : %zu bytes\n", strlen(msg));
    printf("Compressed size : %zu bytes\n", comp_len);
    printf("ZLIB CRC-32     : 0x%08x\n", crc);
    printf("Roundtrip match : %s\n", strcmp(msg, restored) == 0 ? "YES" : "NO");
    return 0;
}
