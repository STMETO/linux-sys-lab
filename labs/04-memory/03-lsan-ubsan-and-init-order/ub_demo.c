#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* 场景 1：有符号整数加法溢出（Signed Integer Overflow）
 * C 标准规定有符号整数溢出属于未定义行为（UB）：
 * 在 -O2 下，编译器假设 base + 100 绝不会溢出，会直接把 (base + 100 < base) 当成恒假删掉！ */
__attribute__((noinline))
void demo_signed_overflow(int base)
{
    if (base + 100 < base) {
        printf("[overflow] caught overflow safely!\n");
    } else {
        printf("[overflow] check bypassed! %d + 100 = %d\n", base, base + 100);
    }
}

/* 场景 2：移位越界（Shift Exponent Out of Bounds）
 * 对 32 位 int 左移 >= 32 位（或负数位）属于未定义行为，不同 CPU 架构结果完全不同 */
__attribute__((noinline))
void demo_bad_shift(int bit_pos)
{
    int mask = 1 << bit_pos;
    printf("[shift] 1 << %d = 0x%x\n", bit_pos, mask);
}

/* 场景 3：未对齐指针解引用（Misaligned Pointer Access）
 * 嵌入式协议解析极常见：把字节数组偏移 +1 的非 4 字节对齐地址强转为 uint32_t* 直接读取 */
__attribute__((noinline))
void demo_misaligned_load(int offset)
{
    uint8_t raw_packet[16] = {0xAA, 0x78, 0x56, 0x34, 0x12, 0x00};
    uint32_t *p_magic = (uint32_t *)(raw_packet + offset);   /* offset=1 时地址不能被 4 整除！ */
    printf("[align] magic = 0x%08x\n", *p_magic);
}

int main(int argc, char *argv[])
{
    const char *mode = (argc >= 2) ? argv[1] : "overflow";

    if (strcmp(mode, "overflow") == 0) {
        demo_signed_overflow(2147483640);
    } else if (strcmp(mode, "shift") == 0) {
        demo_bad_shift(32);
    } else if (strcmp(mode, "align") == 0) {
        demo_misaligned_load(1);
    } else {
        fprintf(stderr, "Usage: %s [overflow|shift|align]\n", argv[0]);
        return 1;
    }
    return 0;
}
