#include <stdio.h> /* printf */

int main(void) {
    /*
     * __aarch64__ 和 __x86_64__ 是编译器在编译期自动定义的预定义宏：
     *   - 使用 aarch64-linux-gnu-gcc 编译时，__aarch64__ 为真；
     *   - 使用本机 gcc（x86_64）编译时，__x86_64__ 为真。
     * 因此同一份源码不需要修改，就可以根据所选编译器编出不同架构的分支。
     */
#if defined(__aarch64__)
    const char *arch = "ARM64 (aarch64)";
#elif defined(__x86_64__)
    const char *arch = "x86_64 (amd64)";
#else
    const char *arch = "unknown";
#endif

    printf("Compiled for : %s\n", arch);
    /* sizeof(void *) 表示当前架构下的指针长度（64 位架构为 8 字节），用 %zu 打印 size_t 类型 */
    printf("Pointer size : %zu bytes\n", sizeof(void *));
    return 0;
}
