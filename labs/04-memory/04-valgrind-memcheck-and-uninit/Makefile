CC          := gcc
COMMON_WARN := -Wall -Wextra -g

all: memcheck_raw memcheck_asan

# 1. 普通编译版（无任何插桩）：直接交给 Valgrind 免重编动态二进制检测
memcheck_raw: memcheck_demo.c
	$(CC) $(COMMON_WARN) -O0 $< -o $@

# 2. ASan+UBSan 对照版：用于直观证明 ASan 抓不到“未初始化内存读取”
memcheck_asan: memcheck_demo.c
	$(CC) $(COMMON_WARN) -O1 -fsanitize=address,undefined -fno-omit-frame-pointer $< -o $@

clean:
	rm -f memcheck_raw memcheck_asan

.PHONY: all clean
