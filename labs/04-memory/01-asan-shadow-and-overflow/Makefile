CC          := gcc
COMMON_WARN := -Wall -Wextra -g
ASAN_FLAGS  := -O1 -fsanitize=address -fno-omit-frame-pointer

all: overflow_raw overflow_asan

# 1. 普通编译版：模拟日常未开启内存检测工具时的默认行为（小越界往往静默不崩溃）
overflow_raw: overflow_demo.c
	$(CC) $(COMMON_WARN) -O0 $< -o $@

# 2. ASan 检测版：开启地址消毒器，保留帧指针便于快速精确回溯调用栈
overflow_asan: overflow_demo.c
	$(CC) $(COMMON_WARN) $(ASAN_FLAGS) $< -o $@

clean:
	rm -f overflow_raw overflow_asan

.PHONY: all clean
