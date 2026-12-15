#include <stdio.h>

int main(void) {
#if defined(__aarch64__)
    const char *arch = "ARM64 (aarch64)";
#elif defined(__x86_64__)
    const char *arch = "x86_64 (amd64)";
#else
    const char *arch = "unknown";
#endif
    printf("Compiled for : %s\n", arch);
    printf("Pointer size : %zu bytes\n", sizeof(void *));
    return 0;
}
